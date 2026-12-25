/*
 * MON 235B (157 decimal): ScratchOpen (SCROP)
 *
 * Opens a file as a scratch file. A maximum of 64 pages of the file is kept when you close the file. Use
 * SET-CLOSED-FILE-SIZE in the SINTRAN-SERVICE-PROGRAM to change this.
 *
 * ND-100 form (the calling block in metadata/calls/235B_SCRATCHOPEN.yaml): X the name, A the default type, T the
 * access code; the skip with A the file number, P+1 with A the code. The silent lane read in the L07 carve
 * (NDInsight re/mon-analysis/235B-ScratchOpen/ND100-CONTRACT.md) that SCROP 103031 goes into the open body that
 * 50B and 220B share, and from there to OPSCR 072163, which opens with FOPEN as 50B does. So the open here is
 * 50B's work part (mon_work_50B_OpenFile). Measured on lane 2 (MON lane high probe M235A, boot 10, as SYSTEM):
 * access 2 on a closed file gave the skip with A 101B; the same file again while open gave 105B; a name no file
 * has gave 056B.
 *
 * Not built, and not measured: what the scratch mark does at the close (the manual's 64 pages kept; OPSCR sets
 * open-file block word 7 bits 15 and 10, which the carve did not follow), and the case where OPSCR closes the
 * file and opens it again. The close here is that of any open file. The ND-500 form was not measured and stops
 * by name.
 */

#include "mon.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_calling_gen.h"
#include <string.h>

MonResult mon_work_235B_ScratchOpen(MonContext* ctx, MonArgs_235B* a) {
    MonArgs_50B b;
    memset(&b, 0, sizeof b);
    memcpy(b.FileName, a->FileName, sizeof b.FileName);
    b.FileName_len = a->FileName_len;
    b.FileName_from_terminal = a->FileName_from_terminal;
    memcpy(b.FileType, a->FileType, sizeof b.FileType);
    b.FileType_len = a->FileType_len;
    b.AccessCode = a->AccessCode;
    const MonResult r = mon_work_50B_OpenFile(ctx, &b);
    a->FileNo = b.FileNo;
    return r;
}

MonResult mon_235B_ScratchOpen(MonContext* ctx) {
    mon_request_halt(ctx, "ScratchOpen (235B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}
