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
 * terminal) reads the name as 50B does (nd-lang probe MONUC, lane 2).
 *
 * nd-lang probe MONDB (docs/measurements/moncall-220b-access-rt-2026-12-10.md), run as SYSTEM, as
 * LANE2, as user RT and as RT programs started by SYSTEM and by user RT: access codes 3, 4, 6, 7,
 * 10B and 11B with the own tier give the answers of mon_rights_open_error, the same in every run.
 * An RT program gets the own tier (MonSession.rt_program, MonRtProgram.started_by); the RT command
 * is refused to other users (LANE2: PROTECTED COMMAND), so an RT program another user started
 * was not seen and stops by name.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_config.h"
#include "mon_session.h"
#include "mon_rt.h"
#include "mon_errors.h"
#include <string.h>
#include <strings.h>

/* The ND-500 entry the registry calls: the generated fetch and return of the same form as 50B. */
MonResult mon_220B_DirectOpen(MonContext* ctx) {
    return mon_nd500_220B(ctx);
}

/* The work part, the same for both CPUs: 50B's open (mon_work_50B_OpenFile). */
MonResult mon_work_220B_DirectOpen(MonContext* ctx, MonArgs_220B* a) {
    /* An RT program: the own tier, as for SYSTEM and RT. Measured for RT programs started by
     * SYSTEM and by user RT (probes MONDA and MONDB); RT is a command of those two only (user
     * LANE2 got PROTECTED COMMAND, MONDB), so a program another user started was not seen and
     * stops by name. BUGS.md M95. */
    const MonRtProgram* rt = mon_session()->rt_program;
    const char* user = rt ? rt->started_by : mon_config_get_current_user();
    const int owner_rights =
        user && (strcasecmp(user, "SYSTEM") == 0 || strcasecmp(user, "RT") == 0);
    if (rt && !owner_rights) {
        mon_request_halt(ctx, "DirectOpen (220B) from an RT program that was not started by user SYSTEM "
                              "or RT is not built");
        return MON_ERROR;
    }
    /* SYSTEM and RT: SEPUS (043100B) takes the "(...)" user part out of a name from an ND-100 program's memory
     * (006-S3FS 103213B-103222B, BUGS.md M156). It skips leading spaces and one leading quote; inside the ( ) a
     * second colon, a quote or an apostrophe gives A 21B, and 220B leaves at 103313B with 21B at P+1. Measured on
     * lane 2 for the second colon (probe MR22U, run 8a, as SYSTEM: "(A:B:SYSTEM)ZQP1'" gave 021B, D T as loaded).
     * The quote inside ( ) is by the carve only. SEPUS's 44B (a user part of 44B bytes) is not built here: such a
     * name is refused further on. The 0-byte and comma checks of 50B's open (FLPAR, before TUSRT) also give 021B. */
    if (owner_rights && ctx->caller_nd100 && !a->FileName_from_terminal) {
        uint32_t k = 0;
        while (k < a->FileName_len && a->FileName[k] == 040u) k++;
        if (k < a->FileName_len && a->FileName[k] == 042u) k++;
        if (k < a->FileName_len && a->FileName[k] == 050u) {
            unsigned colons = 0;
            for (k++; k < a->FileName_len && a->FileName[k] != 051u && a->FileName[k] != 0u; k++) {
                const uint8_t ch = a->FileName[k];
                if (ch == 072u && ++colons < 2u) continue;
                if (ch == 072u || ch == 042u || ch == 047u) {
                    mon_set_error(ctx, MON_ERR_ILLEGAL_CHARACTER); /* 021B */
                    return MON_ERROR;
                }
            }
        }
    }
    /* 0 bytes in a name from an ND-100 program: 021B, in 50B's open below (probes MDSB and M2ZN, BUGS M156). */
    MonArgs_50B o;
    memset(&o, 0, sizeof o);
    memcpy(o.FileName, a->FileName, sizeof o.FileName);
    o.FileName_len = a->FileName_len;
    /* X = 0 on the ND-100: the name from the terminal, read as 50B reads it (nd-lang probe MONUC,
     * lane 2, 2026-12-11: no prompt, the name echoed up to RETURN as a bare CR, MONUC:MAC opened
     * with the skip return and 101B in A, NOSUCHFILEX 056B at P+1). BUGS.md M95. */
    o.FileName_from_terminal = a->FileName_from_terminal;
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
