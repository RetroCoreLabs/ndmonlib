/*
 * MON 513B (331 decimal): XMSGCallB (B5XMSG) - the ND-500's door to XMSG.
 *
 * SINTRAN III's B5XMSG shares one body with A5XMSG (512B): NDInsight
 * SINTRAN/NPL-SOURCE/NPL/MP-P2-N500.NPL, SUBR A5XMSG,B5XMSG, labels A5XMSG: B5XMSG: with no branch
 * on the number. The door itself is mon_xmsg_nd500_door in mon_200B_XMSGFunction.c, so the ND-500
 * runs the same XMSG work part as the ND-100's 200B (one XMSG, two calling forms). Measured: nd-lang
 * probe G513A on lane 2 (docs/measurements/xmsg-nd500-door-2026-12-05.md there).
 */

#include "mon.h"

MonResult mon_xmsg_nd500_door(MonContext *ctx);

MonResult mon_513B_XMSGCallB(MonContext *ctx)
{
    return mon_xmsg_nd500_door(ctx);
}
