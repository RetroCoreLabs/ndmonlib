/*
 * MON 236B (158 decimal): SetPermanentOpen (SPERD)
 *
 * Sets a file permanently open. The file is not closed by CloseFile with -1 as file number. You have to specify the file number or -2.
 * 
 * - The file must already be open.
 * - Only mass-storage files can be set permanently open.
 * - The file is not closed when your program terminates.
 *
 * Parameters:
 *   [I] FileNumber (INTEGER): input
 *
 * What SINTRAN III does (L07 carve, NDInsight tools/sintran-segment-carver/versions/L-VSX-500/re/mon-analysis/
 * 236B-SetPermanentOpen): SETPO 072465B checks the file number, walks the open-file table for its entry, tests bit 14
 * of entry word 7 (error 133B when it is 0) and sets bit 15 of that word (072575B-072577B), the permanent mark; error
 * 132B or 133B for a number out of range or not open. Nothing is opened.
 *
 * Not built yet (BUGS M215): ndmonlib's open-file entry has no permanent mark, and close-all (43B -1) and a program's
 * end do not skip one, and the call has not been measured on lane 2. It stops by name. The generated stub this
 * replaces answered error -1 to every call, which SINTRAN III never gives.
 */

#include "mon.h"

MonResult mon_236B_SetPermanentOpen(MonContext* ctx) {
    mon_request_halt(ctx, "SetPermanentOpen (236B): the permanent-open mark is not built"); /* BUGS M215 */
    return MON_ERROR;
}
