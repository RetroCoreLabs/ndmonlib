/*
 * mon_host_services.c - the host-services table (include/ndmon/mon_host_services.h).
 */
#include <string.h>

#include "mon_host_services.h"
#include "mon_session.h"

static MonHostServices s_services;

void mon_host_services_set(const MonHostServices* h)
{
    if (h) {
        s_services = *h;
    } else {
        memset(&s_services, 0, sizeof s_services);
    }
    mon_rt_set_host(s_services.rt);
    mon_slicer_set_host(s_services.slicer, s_services.slicer_ctx);
}

const MonHostServices* mon_host_services(void)
{
    return &s_services;
}

void mon_session_hooks_of(const MonSession* s, MonSessionHooks* out)
{
    if (s) {
        const MonSessionHooks* own = &s->hooks;
        if (own->execute_command || own->call_command || own->start_program || own->terminal_output) {
            *out = *own;
            return;
        }
    }
    if (s_services.session) {
        *out = *s_services.session;
    } else {
        memset(out, 0, sizeof *out);
    }
}
