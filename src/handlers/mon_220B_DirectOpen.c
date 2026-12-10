/*
 * MON 220B (144 decimal): DirectOpen (DOPEN)
 *
 * Opens a file. For public users this monitor call is identical to OpenFile (50B); user SYSTEM
 * and user RT are given the same access rights as the owner of a file (ND-860228.2 EN).
 *
 * Parameters (the same as 50B):
 *   [O] FileNumber (INTEGER2), [I] AccessCode (INTEGER2), [I] FileName (STRING),
 *   [I] FileType (STRING)
 *
 * Measured on SINTRAN III VSX/500 L (nd-lang probe G220 on lane 2, user LANE2, a PLANC-500
 * program, 2026-12-01): 220B answered exactly as 50B. G503D:DATA access 1 and access 0 gave
 * 101B, NOSUCHX:DATA 056B with FileNumber not written, TERMINAL:SYMB access 2 gave 1, and the
 * same file opened twice with access 1 gave 101B then 102B (as 50B, nd-lang probe G5DA). So the
 * call goes through the 50B path: the same argument fetch (the CALLG list has the same four
 * parameters) and the same work in the file layer.
 *
 * ND-100 (the entry mon_nd100_220B, generated from the calling: block of 220B_DirectOpen.yaml):
 * the register form of 50B, X the name, A the default type, T the access code, the number in A on
 * the skip return. From the manual example and the L07 carve: DOPEN (103026B) sets two flag bits
 * and enters the OPEN body (103041B) that OPFIL (50B) enters too. Not measured from an ND-100
 * program on lane 2.
 *
 * Users SYSTEM and RT get the owner's rights (manual). Measured on lane 2 (nd-lang probe MONDA,
 * an ND-100 MAC program, docs/measurements/moncall-220b-other-user-2026-12-10.md), run as
 * SYSTEM, as user RT and as an RT program, on three files of user LANE2; the three runs gave the
 * same answers:
 *   own RW, public N: 220B access 1, 0 and 2 opened, 5 gave 110B; 50B gave 111B (1), 106B (0)
 *   own N,  public R: 220B 111B (1), 106B (0); 50B opened with 1, 106B with 0
 *   all N:            220B and 50B 111B (1)
 * So 220B takes the file's own tier in place of the tier the user would get, and goes on as 50B
 * (open_owner_rights, mon_file_open_owner_rights). X = 0 on the ND-100 (the name from the
 * terminal) is not measured and stops by name.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_config.h"
#include <string.h>
#include <strings.h>

/* The ND-500 entry the registry calls: the generated fetch and return of the same form as 50B. */
MonResult mon_220B_DirectOpen(MonContext* ctx) {
    return mon_nd500_220B(ctx);
}

/* The work part, the same for both CPUs: 50B's open (mon_work_50B_OpenFile). */
MonResult mon_work_220B_DirectOpen(MonContext* ctx, MonArgs_220B* a) {
    if (a->FileName_from_terminal) {
        mon_request_halt(ctx, "DirectOpen (220B) with X = 0 (the name from the terminal) was not measured on SINTRAN III");
        return MON_ERROR;
    }
    const char* user = mon_config_get_current_user();
    const int owner_rights =
        user && (strcasecmp(user, "SYSTEM") == 0 || strcasecmp(user, "RT") == 0);
    MonArgs_50B o;
    memset(&o, 0, sizeof o);
    memcpy(o.FileName, a->FileName, sizeof o.FileName);
    o.FileName_len = a->FileName_len;
    memcpy(o.FileType, a->FileType, sizeof o.FileType);
    o.FileType_len = a->FileType_len;
    o.AccessCode = a->AccessCode;
    o.FileNo = a->FileNo;
    const int was = ctx->open_owner_rights;
    ctx->open_owner_rights = owner_rights;
    const MonResult r = mon_work_50B_OpenFile(ctx, &o);
    ctx->open_owner_rights = was;
    a->FileNo = o.FileNo;
    return r;
}
