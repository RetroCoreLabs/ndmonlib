/*
 * mon_host_services.h - the one table of what the host (sintranx, or nd100x/nd500x in shell mode)
 * does for ndmonlib. Design: docs/plan-host-services.md (sintranx PLAN I1).
 *
 * The entries are the host hooks that each had their own setter before. The old setters
 * (mon_rt_set_host, mon_slicer_set_host, mon_fa_client_set_host) stay and keep working;
 * mon_host_services_set hands each entry to them, so a host may use either.
 *
 * The session entry is the default for a session that set no hooks of its own
 * (mon_session_set_hooks); a session with any of its own keeps all of its own.
 *
 * Not an entry, on purpose (read in the code):
 *  - MonXmsgNetOps: one per XMSG kernel, and mon_xmsg_net attaches its own ops to the kernel it
 *    serves (src/net/mon_xmsg_net.c, mon_xmsg_set_net(k, &ops)); there is no host table to give.
 */
#ifndef NDMON_MON_HOST_SERVICES_H
#define NDMON_MON_HOST_SERVICES_H

#include "mon_rt.h"
#include "mon_slicer.h"

#ifdef __cplusplus
extern "C" {
#endif

struct MonSession;
struct MonSessionHooks;  /* mon_session.h */
struct MonFaClientHost;  /* src/cosmos/mon_fa_client.h (library mon_fa_client) */
struct MonDirectoryHost; /* the directory and file entry, docs/plan-host-services.md section 3 */
struct MonNd500DomainHost; /* mon_nd500_domain.h: 60B places and runs an ND-500 domain through it */

typedef struct MonHostServices {
    const struct MonSessionHooks*  session;     /* NULL: the process-wide functions (mon.h) */
    const MonRtHost*               rt;          /* NULL: RT programs stop by name */
    MonSlicerHostFn                slicer;      /* NULL: no slicer host */
    void*                          slicer_ctx;
    const struct MonFaClientHost*  fa_client;   /* NULL: no remote file access; read by mon_fa_client */
    const struct MonDirectoryHost* directories; /* NULL: the built-in lookup (shell mode) */
    const struct MonNd500DomainHost* nd500_domain; /* NULL: 60B 10B and 12B from an ND-100 program stop by name */
} MonHostServices;

/* Sets the table (copied; the entries it points at must outlive it) and hands rt and slicer to
 * mon_rt_set_host and mon_slicer_set_host. NULL takes every entry away. */
void mon_host_services_set(const MonHostServices* h);

/* The table as last set; every entry NULL before the first set. Never NULL. */
const MonHostServices* mon_host_services(void);

/* The hooks that serve session s: its own when it set any, else the table's session entry, else
 * none (all NULL; the process-wide functions of mon.h then serve). s NULL: the table's or none. */
void mon_session_hooks_of(const struct MonSession* s, struct MonSessionHooks* out);

#ifdef __cplusplus
}
#endif

#endif
