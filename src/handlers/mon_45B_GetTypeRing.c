/*
 * MON 45B (37 decimal) - GTYPR (Get Type Ring), ND-500 monitor call.
 *
 * Source: ND-60.136.04A ND-500 Loader Monitor, MON-call table (45B GTYPR
 *   <unit> <typing> <status> <Sintran III open file number>); its purpose is to
 *   hand back the SINTRAN III file number that DVINST (MON 503B) needs, plus a
 *   TYPING word (flag bits + open file number) and a status word. Equivalent to
 *   FSMTY (MON 327B) function 4 (ND-60230-5-EN K-version, section 16.6.4:9475).
 *
 * IMPLEMENTATION NOTE (see Developer/MON/calls/45B_GetTypeRing.yaml):
 *   The carved L07 dispatch actually routes an ND-500 45B to the native DBRK
 *   worker (byte-verified: MCHANDEL falls through GO NORMMC -> MCTAB[45B]=BDBRK;
 *   N5MPA patch slot is the no-op default). But the FraTor ND-500 tools EMIT 45B
 *   with GTYPR's 4-arg signature and consume the returned file number, so nd500x
 *   services it as GTYPR (decision recorded 2026-07-30) to make those tools run.
 *
 *   On nd500x the ND-500 open-file number IS the SINTRAN file number (the
 *   file-table key), so the returned <Sintran III open file number> is the input
 *   <unit> (identity).
 *
 *   TYPING is the TYPRING word of the device data field ("Device type bits and ring",
 *   ND-60.112.01 SINTRAN III System Documentation Appendix A - Data Fields, section 4
 *   "Bits in TYPRING": bit 15 5IOBT INBT/OUTBT allowed, bit 14 5RFILE File, bit 12
 *   5ISET IOSET allowed, bit 11 5COM communication channel, among others). The values
 *   given are the ones SINTRAN III VSX/500 L gave (lane 2, nd-lang probe G45,
 *   2026-11-30): 114054B for unit 1, 40000B for the scratch file (file 100B).
 */

/* TYPRING of unit 1, the login terminal, as SINTRAN III VSX/500 L gave it (probe G45):
 * bits 15, 12, 11, 5, 3 and 2. The FORTRAN-500 K02 runtime copies it into the unit's
 * control block and tests bit 15 (5IOBT, INBT/OUTBT allowed); with 0 it never set the
 * unit's output routine and a WRITE(1,..) called address 0 (ndmonlib BUGS.md M27). */
#define GTYPR_TYPRING_OWN_TERMINAL 0114054u
#define GTYPR_TYPRING_TERMINAL 0114044u   /* a terminal by its device number (GTNA) */
/* TYPRING of an open mass-storage file: bit 14, 5RFILE "File" (Appendix A section 4);
 * SINTRAN III gave exactly this for the scratch file, file 100B (probe G45). */
#define GTYPR_TYPRING_FILE 0040000u

#include "mon_session.h"
#include "ndmon/mon.h"
#include "ndmon/mon_log.h"
#include "ndmon/mon_file_table.h"
#include "ndmon/mon_errors.h"

/*
 * Shared GTYPR core, also called by MON 327B FSMTY function 4 (which shifts the
 * argument indices by one for its leading function-code word). Pass -1 for any
 * output index the caller did not supply. Fills:
 *   typing  : the TYPRING word (GTYPR_TYPRING_OWN_TERMINAL, GTYPR_TYPRING_FILE)
 *   status  : bit 0 = open for write, bit 1 = terminal/TAD (ndfs-extensions 3.4)
 *   sfn     : SINTRAN III open file number (= input unit on nd500x, identity)
 */
void mon_gtypr_fill(MonContext* ctx, int unit_idx, int typing_idx,
                    int status_idx, int filenum_idx) {
    /* A second TERMINAL number (130B) answers as file 1: TypeRing 114054B, status 3 and
     * SINTRAN file number 1 (nd-lang probe G5TN cases 5 to 10). */
    /* The own terminal's number (47B) is not answered as 1: see the last case below. */
    uint32_t unit = mon_read_param_word(ctx, unit_idx);
    if (mon_file_is_terminal_number(unit)) unit = 1u;
    /* Unit 0 answers as unit 1, the own terminal: 114054B, status 3, file number 1, before
     * and after 336B function 0 (nd-lang probe G45Z, lane 2; ADA's run-time asks it). */
    if (unit == 0u) unit = 1u;
    OpenFileEntry* e = mon_file_table_get((int)unit);

    uint32_t typing = 0;
    uint32_t status = 0;
    /* identity: file-table key == SINTRAN file number; for a number an ND-500 program gave
     * a file (50B) the file's own number: under SINTRAN III FORTRAN-500-K02 opened its unit
     * 12B, asked 45B on 12B and then 62B on 101B, the next free file number (lane-2 MON log,
     * nd-lang docs/measurements/fortran500-2026-12-02.md; the 45B answer itself is inference
     * from that 62B) */
    uint32_t sfn = (uint32_t)mon_file_number_resolve((int)unit);

    if (unit == 1u) {
        /* File number 1 is the user's own terminal, always open for read and write.
         * SINTRAN III VSX/500 L (lane 2, nd-lang probe G45, 2026-11-30): unit 1 gives
         * status 3 (open for write, terminal) and file number 1. The FORTRAN-500 K02
         * runtime reads this status before WRITE(1,..); status 0 made it stop with
         * 106B "not write access" (ndmonlib BUGS.md M27). TYPING there was 114054B. */
        status = 3u;
        typing = GTYPR_TYPRING_OWN_TERMINAL;
    } else if (e && e->in_use) {
        /* bit 0 = open for write. The SINTRAN access codes (mon_file_table.h ACCESS_*): 1
         * sequential read, 3 random read and 7 random read on a contiguous file do not write;
         * the others do. Measured: access 3 gave 0 (nd-lang probe G41C case 4, lane 2) and
         * the scratch file 1 (probe G45); the other codes follow the bit's meaning
         * (inference). Before, every code but 0 gave 1, from a comment that read the codes
         * as 0 read, 1 write, 2 read/write, and COBOL-85-K01 read a file it had opened for
         * input as one open for write (nd-lang BUGS.md P15). */
        if (e->access_mode != ACCESS_SEQ_READ && e->access_mode != ACCESS_RAND_READ &&
            e->access_mode != ACCESS_RAND_READ_CTG) {
            status |= 1u;
        }
        /* bit 1 = spooling file or terminal/TAD (0 for a plain mass-storage file) */
        if (e->is_terminal) status |= 2u;
        /* A mass-storage file: the TYPRING SINTRAN III gave for the scratch file. A
         * terminal opened as a file is not measured and keeps 0. */
        if (!e->is_terminal) typing = GTYPR_TYPRING_FILE;
    } else if (is_terminal(unit)) {
        /* A terminal's device number, the own one too: 114044B, status 3 and the number (44B, 46B, 61B, 1040B,
         * 1041B and 47B, at the console and at 47B; nd-lang probe GTNA). A TAD was not measured. */
        status = 3u;
        typing = GTYPR_TYPRING_TERMINAL;
    }

    if (typing_idx  >= 0) mon_write_param_word(ctx, typing_idx,  typing);
    if (status_idx  >= 0) mon_write_param_word(ctx, status_idx,  status);
    if (filenum_idx >= 0) mon_write_param_word(ctx, filenum_idx, sfn);
}

MonResult mon_45B_GetTypeRing(MonContext* ctx) {
    if (ctx->arg_count < 1) {
        mon_log(MON_LOG_WARN, "MON 45B GTYPR: missing parameters (need >=1, got %u)",
                ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);   /* 157B */
        return MON_ERROR;
    }

    /* A file number that is not open: SINTRAN III VSX/500 L gave the error return
     * with 002B and left the three outputs as they were (lane 2, probe G45 case 3,
     * unit 110B). */
    {
        uint32_t unit = mon_read_param_word(ctx, 0);
        OpenFileEntry* e = mon_file_table_get((int)unit);
        if (is_terminal(unit) && mon_terminal_is_tad(unit)) {
            mon_request_halt(ctx, "GetTypeRing (45B) of a TAD was not measured");
            return MON_ERROR;
        }
        if (unit != 0u && unit != 1u && !(e && e->in_use) && !is_terminal(unit)) {
            mon_log(MON_LOG_DEBUG, "MON 45B GTYPR: unit %u is not open -> 002B", unit);
            mon_set_error(ctx, MON_ERR_BAD_FILE_NUMBER);   /* 002B */
            return MON_ERROR;
        }
    }

    mon_gtypr_fill(ctx, 0,
                   ctx->arg_count > 1 ? 1 : -1,
                   ctx->arg_count > 2 ? 2 : -1,
                   ctx->arg_count > 3 ? 3 : -1);

    mon_log(MON_LOG_DEBUG, "MON 45B GTYPR: unit=%u -> sintran-file-number=%u",
            mon_read_param_word(ctx, 0), mon_read_param_word(ctx, 0));
    mon_set_success(ctx);
    return MON_SUCCESS;
}
