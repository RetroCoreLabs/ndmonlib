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
 * Users SYSTEM and RT get the owner's rights (manual). On a file of their own the owner's rights
 * are their own, so the open is that of 50B. A name with another user in brackets is not
 * measured and stops by name, as does X = 0 on the ND-100 (the name from the terminal).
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

/* 1 when the name names a user other than user in brackets: "(OTHER)NAME". */
static int names_other_user(const uint8_t* name, uint32_t len, const char* user) {
    uint32_t i = 0;
    while (i < len && (name[i] & 0177u) == 040u) i++;
    if (i >= len || (name[i] & 0177u) != 050u) return 0;   /* no ( */
    const uint32_t from = ++i;
    while (i < len && (name[i] & 0177u) != 051u && (name[i] & 0177u) != 047u) i++;
    const uint32_t n = i - from;
    if (!user || n != strlen(user)) return 1;
    for (uint32_t k = 0; k < n; k++) {
        const char ch = (char)(name[from + k] & 0177u);
        const char up = (ch >= 0141 && ch <= 0172) ? (char)(ch - 040) : ch;
        const char uu = (user[k] >= 0141 && user[k] <= 0172) ? (char)(user[k] - 040) : user[k];
        if (up != uu) return 1;
    }
    return 0;
}

/* The work part, the same for both CPUs: 50B's open (mon_work_50B_OpenFile). */
MonResult mon_work_220B_DirectOpen(MonContext* ctx, MonArgs_220B* a) {
    if (a->FileName_from_terminal) {
        mon_request_halt(ctx, "DirectOpen (220B) with X = 0 (the name from the terminal) was not measured on SINTRAN III");
        return MON_ERROR;
    }
    const char* user = mon_config_get_current_user();
    if (user && (strcasecmp(user, "SYSTEM") == 0 || strcasecmp(user, "RT") == 0)
        && names_other_user(a->FileName, a->FileName_len, user)) {
        mon_request_halt(ctx, "DirectOpen (220B) for user SYSTEM or RT on another user's file (the owner's access rights) was not measured on SINTRAN III");
        return MON_ERROR;
    }
    MonArgs_50B o;
    memset(&o, 0, sizeof o);
    memcpy(o.FileName, a->FileName, sizeof o.FileName);
    o.FileName_len = a->FileName_len;
    memcpy(o.FileType, a->FileType, sizeof o.FileType);
    o.FileType_len = a->FileType_len;
    o.AccessCode = a->AccessCode;
    o.FileNo = a->FileNo;
    const MonResult r = mon_work_50B_OpenFile(ctx, &o);
    a->FileNo = o.FileNo;
    return r;
}
