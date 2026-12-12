/*
 * mon_host_services.h - the one table of what the host (sintranx, or nd100x/nd500x in shell mode)
 * does for ndmonlib. Design: docs/plan-host-services.md (sintranx PLAN I1).
 *
 * The entries are the host hooks that each had their own setter before. The old setters
 * (mon_rt_set_host, mon_slicer_set_host, mon_fa_client_set_host) stay and keep working;
 * mon_host_services_set hands each entry to them, so a host may use either.
 *
 * Not entries here, on purpose (read in the code):
 *  - MonSessionHooks: one per session (mon_session_set_hooks); stays per session.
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

struct MonFaClientHost;  /* src/cosmos/mon_fa_client.h (library mon_fa_client) */
struct MonDirectoryHost; /* the directory and file entry, docs/plan-host-services.md section 3 */

typedef struct MonHostServices {
    const MonRtHost*               rt;          /* NULL: RT programs stop by name */
    MonSlicerHostFn                slicer;      /* NULL: no slicer host */
    void*                          slicer_ctx;
    const struct MonFaClientHost*  fa_client;   /* NULL: no remote file access; read by mon_fa_client */
    const struct MonDirectoryHost* directories; /* NULL: the built-in lookup (shell mode) */
} MonHostServices;

/* Sets the table (copied; the entries it points at must outlive it) and hands rt and slicer to
 * mon_rt_set_host and mon_slicer_set_host. NULL takes every entry away. */
void mon_host_services_set(const MonHostServices* h);

/* The table as last set; every entry NULL before the first set. Never NULL. */
const MonHostServices* mon_host_services(void);

#ifdef __cplusplus
}
#endif

#endif
