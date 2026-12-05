/*
 * MON 512B (330 decimal): XMSGCallA (A5XMSG) - the ND-500's door to XMSG, the same body as 513B
 * B5XMSG (NDInsight SINTRAN/NPL-SOURCE/NPL/MP-P2-N500.NPL, SUBR A5XMSG,B5XMSG). nd-lang probe
 * G513A case 5 on lane 2: XFOPN through 512B answered as through 513B. The door is
 * mon_xmsg_nd500_door in mon_200B_XMSGFunction.c.
 */

#include "mon.h"

MonResult mon_xmsg_nd500_door(MonContext *ctx);

MonResult mon_512B_XMSGCallA(MonContext *ctx)
{
    return mon_xmsg_nd500_door(ctx);
}
