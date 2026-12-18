/*
 * MON 135B (93 decimal): WaitForRestart (RTWT)
 *
 * Sets the RT program in a waiting state. It is restarted by StartRTProgram or @RT. Execution continues after the
 * monitor call.
 *
 * ND-100 form (calling.nd100 in the YAML), measured on lane 2 (nd-lang probes XWRT and XWSN, SINTRAN III VSX/500 L
 * on nd100x, run by RT as user SYSTEM; docs/measurements/xmsg-200b-plan-2026-12-18.md section 6): an RT program
 * that armed its one XMSG port with XFGST+XFWAK (040017B) and then made 135B waited (LIST-RT-DESCRIPTION: PASSIVE
 * ... RTWT, P after the call); a letter by name to that port (an XSLET from another program) made the call come
 * back at P+1, and the program went on after it. Here the call asks for a wait of its own (mon_wait.h) on the XMSG
 * counter, and comes back when mon_rt_restart_waiting has marked the program woken.
 *
 * Stopped by name: 135B from a program that is not an RT program, with no run library to make the wait, from an
 * ND-500 program, and every other restart (StartRTProgram, @RT, a message sent straight to the port, a letter that
 * came before the call, a timer): not measured. What the registers hold after the call is not measured (XWRT
 * printed none of them); they are left as they were (ndmonlib BUGS M164).
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_session.h"
#include "mon_rt.h"
#include "mon_xmsg.h"
#include "mon_wait.h"

MonResult mon_135B_WaitForRestart(MonContext* ctx) {
    mon_request_halt(ctx, "135B WaitForRestart from an ND-500 program: no ND-500 form was measured");
    return MON_ERROR;
}

MonResult mon_work_135B_WaitForRestart(MonContext* ctx, MonArgs_135B* a) {
    (void)a;
    MonSession* s = mon_session();
    MonRtProgram* p = s ? s->rt_program : NULL;
    if (!p) {
        mon_request_halt(ctx, "135B WaitForRestart: called from a program that is not an RT program (not measured)");
        return MON_ERROR;
    }
    if (ctx->wait_retry && p->rtwt && p->rtwt_woken) {
        /* XWRT: the letter came; the program goes on after the call */
        p->rtwt = 0;
        p->rtwt_woken = 0;
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    if (!ctx->waits_made) {
        mon_request_halt(ctx, "135B WaitForRestart: no run library makes the RT program's wait");
        return MON_ERROR;
    }
    MonXmsg* k = mon_xmsg_system();
    if (!k) {
        mon_request_halt(ctx, "135B WaitForRestart: XMSG is not started, and no other restart is built (not measured)");
        return MON_ERROR;
    }
    p->rtwt = 1;
    p->rtwt_woken = 0;
    s->xmsg_wait.stop = ctx->run_stop;
    s->xmsg_wait.events = &mon_system()->xmsg_events;
    const MonCallWait w = {mon_xmsg_wait, (void*)&s->xmsg_wait, mon_xmsg_events(k), "135B RTWT", -1};
    mon_request_wait(ctx, &w);
    return MON_SUCCESS;
}
