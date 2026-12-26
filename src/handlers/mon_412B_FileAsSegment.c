/*
 * MON 412B [FSCNT/FileAsSegment]
 *
 * Connects a file as a segment to your domain. You can then access the file
 * as a logical segment. This reduces the access time.
 *
 * - The file must be open.
 * - The file is disconnected when it is closed.
 * - A file may be connected to several processes simultaneously.
 * - You may not use ReadFromFile (MON 117) or WriteToFile (MON 120) on a
 *   file which is connected as a segment.
 *
 * Parameters:
 *   [I] FileNo (INTEGER): File number (64-127)
 *   [I] LogSegmentNo (INTEGER): Logical segment number to use (0 = first free)
 *   [I] AccessType (INTEGER): 0 = file contains initial data, 1 = uninitialized/
 *                             empty, 2 = primarily sequential, 3 = combination
 *                             of 1 and 2. (NOT read/write/rdwr - the segment's
 *                             read/write capability comes from the file's OPEN
 *                             mode.) Corrected per 412B_FileAsSegment.yaml + carve.
 *   [O] SegmentNo (INTEGER): Actual segment number assigned (returned in W1)
 *
 * Now REAL: maps the open file's bytes into an MMU/PST-backed logical segment in
 * the caller's (CED) domain via ctx->connect_file_as_segment. Unblocks CAT-500's
 * scratch-as-segment reads (the C compiler back-end). Handoff:
 * docs/HANDOFF_412B_FSCNT_FileAsSegment.md.
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN)
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"

MonResult mon_412B_FileAsSegment(MonContext* ctx) {
    /* Defensive check for argument count */
    if (ctx->arg_count < 3) {
        mon_log(MON_LOG_WARN, MON_ID_412B ": Missing parameters (need 3, got %u)",
                ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }

    /* Read parameters */
    uint32_t file_no = mon_read_param_word(ctx, 0);
    uint32_t log_segment_no = mon_read_param_word(ctx, 1);
    uint32_t access_type = mon_read_param_word(ctx, 2);

    MON_LOG_IN_WORD(ctx, 0, "FileNo");
    MON_LOG_IN_WORD(ctx, 1, "LogSegmentNo");
    MON_LOG_IN_WORD(ctx, 2, "AccessType");

    mon_log(MON_LOG_DEBUG, MON_ID_412B ": IN: FileNo=%o, LogSegmentNo=%o, AccessType=%o",
            file_no, log_segment_no, access_type);

    /* Validate file number is in mass storage range */
    if (!is_mass_storage_file(file_no)) {
        mon_log(MON_LOG_WARN, MON_ID_412B ": Invalid file number %o (must be 100-177)", file_no);
        mon_set_error(ctx, MON_ERR_FILE_NUMBER_RANGE);  /* 127B File number out of range */
        return MON_ERROR;
    }

    /* Validate access type. Per the YAML/carve, AccessType is
     *   0 = file contains initial data, 1 = uninitialized/empty,
     *   2 = primarily sequential, 3 = combination of 1 and 2.
     * (NOT read/write/rdwr - the read/write capability comes from the file's
     * OPEN mode, below.) */
    if (access_type > 3) {
        mon_log(MON_LOG_WARN, MON_ID_412B ": Invalid access type %o (must be 0-3)", access_type);
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);  /* 174B Illegal parameter */
        return MON_ERROR;
    }

    /* Check file is open */
    OpenFileEntry* entry = mon_file_table_get((int)file_no);
    MON_FILE_ACCESS_UNMEASURED(ctx, entry, "FileAsSegment (412B)");  /* BUGS.md M23 */
    if (!entry || !entry->in_use) {
        mon_log(MON_LOG_WARN, MON_ID_412B ": File %o not open", file_no);
        mon_set_error(ctx, MON_ERR_FILE_NOT_OPEN);  /* 132B No file opened with this number */
        return MON_ERROR;
    }

    /* Check if already mapped */
    if (entry->mapped_as_segment) {
        mon_log(MON_LOG_WARN, MON_ID_412B ": File %o already mapped to segment %o",
                file_no, entry->mapped_segment_no);
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);  /* 174B Illegal parameter */
        return MON_ERROR;
    }

    /* A logical segment above 37B: SINTRAN III VSX/500 L gave the error return with 174B ILLEGAL PARAMETER, the
     * answer cell not written (nd-lang probe M2G41 on lane 2, 2026-12-22: 400B and 40B on a file just opened with
     * 50B access 2; 37B was made). Access types 0, 2, 3 and 1 with segment 0 were all made with no error; what a
     * program reads through the segment for each type was not measured (BUGS.md M182). */
    if (log_segment_no > 037u)
    {
        mon_log(MON_LOG_DEBUG, MON_ID_412B ": segment %oB above 37B: 174B", log_segment_no);
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER); /* 174B, M2G41 */
        return MON_ERROR;
    }

    /* Capability access mode comes from the FILE'S OPEN MODE, not AccessType.
     * Read-only open modes -> RO segment; everything else -> RW. */
    int writable = !(entry->access_mode == ACCESS_SEQ_READ ||
                     entry->access_mode == ACCESS_RAND_READ ||
                     entry->access_mode == ACCESS_RAND_READ_CTG);

    if (!ctx->connect_file_as_segment) {
        mon_log(MON_LOG_WARN, MON_ID_412B ": no connect_file_as_segment callback");
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);
        return MON_ERROR;
    }

    /* A file kept plain on the host with its parity in the side file (NAME.TYPE.xat, "ndfs.parity"):
     * the segment callback maps the host bytes as they are, and a segment holds the bytes as SINTRAN
     * keeps them on the disc, parity and all. So the file is made raw first (the parity put back into
     * its bytes on the host, the key taken out), as a write of a byte with odd parity does; the
     * segment and its write-back then see the disc's bytes. Lane 2 (nd-lang probe G412E, MON lane
     * low's run 2026-12-26): on "G412E-D":DATA, made by 50B access 2 and closed empty (flagged here),
     * opened with access 3, 412B segment 0 with access type 0 and with 2 gave the normal return,
     * ERRCODE 0, segment 2. */
    if (entry->parity_flag && mon_file_table_make_raw(entry) != 0) {
        mon_request_halt(ctx, MON_ID_412B ": the file is flagged ndfs.parity in its .xat side"
                              " file and could not be made raw before it is mapped");
        return MON_ERROR;
    }

    /* Ensure the file's bytes are on disk before we map them. */
    if (entry->host_file) mon_file_host_flush(entry);

    uint32_t assigned = 0;
    int rc = ctx->connect_file_as_segment(ctx->cpu, ctx->machine,
                 /*domain=*/ 0xFF /* callback resolves to CED */,
                 log_segment_no, access_type, writable,
                 entry->host_path, entry->object_entry.bytes_in_file, &assigned);
    if (rc != 0) {
        mon_log(MON_LOG_WARN, MON_ID_412B ": connect failed rc=%d for '%s'", rc, entry->host_path);
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);  /* 174B Illegal parameter */
        return MON_ERROR;
    }

    entry->mapped_as_segment = true;
    entry->mapped_segment_no = assigned;
    entry->segment_access_type = (uint8_t)access_type;

    mon_log(MON_LOG_INFO, MON_ID_412B ": OUT: File %o connected as segment %o "
            "(accessType=%o, writable=%d, bytes=%u)",
            file_no, assigned, access_type, writable, entry->object_entry.bytes_in_file);

    /* Return the assigned segment number to the CALLER'S OUTPUT PARAMETER (arg 3).
     * This is how callers learn which segment the file landed on, and therefore
     * which address to read it at. Verified against CAT-500 (cat-cat5-b06.dom):
     * its wrapper issues
     *     call MON 412B, $0x4, b.0x14, b.0x18, b.0x1C, @b.0x20
     * i.e. a 4th, indirect OUT argument. Without this write the caller keeps the
     * cell's stale value (0), addresses segment 0, reads zeros instead of the
     * mapped file, and then fails - and its later 413B FSCDNT(LogSegmentNo=0)
     * mismatches the real segment too. */
    if (ctx->arg_count >= 4) {
        mon_write_param_word(ctx, 3, assigned);
    }

    /* Also leave it in W1: some callers read the result register instead. */
    ctx->set_error_code(ctx->cpu, (int32_t)assigned);

    mon_set_success(ctx);
    return MON_SUCCESS;
}
