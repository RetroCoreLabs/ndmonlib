/*
 * mon_host_services.c - the host-services table (include/ndmon/mon_host_services.h).
 */
#include <string.h>

#include "mon_host_services.h"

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
