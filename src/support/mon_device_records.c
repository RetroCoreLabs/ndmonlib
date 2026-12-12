/*
 * mon_device_records.c - the logical-device database (mon_device_records.h).
 */
#include "mon_device_records.h"
#include "mon_session.h"
#include "mon_xat.h" /* mon_json_load_file */
#include "cJSON.h"

#include <stdio.h>
#include <string.h>

/* The type of a JSON value, 0..177777B; -1 when missing or out of range. */
static int32_t json_type(const cJSON* o) {
    const cJSON* v = cJSON_GetObjectItemCaseSensitive(o, "terminal_type");
    if (!cJSON_IsNumber(v) || v->valuedouble < 0.0 || v->valuedouble > 65535.0) return -1;
    return (int32_t)v->valuedouble;
}

/* Fills the records of the terminal list from DEVICES.JSON of the present SINTRAN root. */
static void load(MonSystem* sys) {
    char path[sizeof sys->sintran_root + 32];
    cJSON* doc;
    const cJSON* e;
    int32_t all;
    memset(sys->devices, 0, sizeof sys->devices);
    for (size_t i = 0; i < sys->terminal_count; i++) {
        sys->devices[i].lu = sys->terminals[i];
        sys->devices[i].mode = MON_DEVICE_MODE_START;
        sys->devices[i].dflag = MON_DFLAG_5ECHO;   /* the image start value (M125) */
    }
    snprintf(sys->devices_root, sizeof sys->devices_root, "%s", sys->sintran_root);
    sys->devices_count = sys->terminal_count;
    snprintf(path, sizeof path, "%s/" MON_DEVICES_FILE, sys->sintran_root);
    doc = mon_json_load_file(path, NULL);
    if (!doc) return;
    all = json_type(doc);
    for (size_t i = 0; all >= 0 && i < sys->terminal_count; i++) sys->devices[i].cttyp = all;
    cJSON_ArrayForEach(e, cJSON_GetObjectItemCaseSensitive(doc, "devices")) {
        const cJSON* d = cJSON_GetObjectItemCaseSensitive(e, "device");
        const int32_t type = json_type(e);
        if (!cJSON_IsNumber(d) || type < 0) continue;
        for (size_t i = 0; i < sys->terminal_count; i++) {
            if ((double)sys->devices[i].lu == d->valuedouble) sys->devices[i].cttyp = type;
        }
    }
    cJSON_Delete(doc);
}

MonDeviceRecord* mon_device_record(uint32_t lu) {
    MonSystem* sys = mon_system();
    if (!sys->devices_root[0] || strcmp(sys->devices_root, sys->sintran_root) != 0 ||
        sys->devices_count != sys->terminal_count) {
        load(sys);
    }
    for (size_t i = 0; i < sys->devices_count; i++) {
        if (sys->devices[i].lu == lu) return &sys->devices[i];
    }
    return NULL;
}

void mon_device_records_reset(void) {
    mon_system()->devices_root[0] = '\0';
}

/* The record of s's own terminal; NULL when it has none (no terminal list, a session with no terminal) */
static MonDeviceRecord* own_record(const MonSession* s) {
    return s->terminal_no != 0u ? mon_device_record(s->terminal_no) : NULL;
}

bool mon_driver_echo(const MonSession* s) {
    const MonDeviceRecord* r = own_record(s);
    return r ? (r->dflag & MON_DFLAG_5ECHO) != 0u : s->tin_driver_echo;
}

void mon_driver_echo_set(MonSession* s, bool on) {
    MonDeviceRecord* r = own_record(s);
    if (r) {
        r->dflag = (uint16_t)(on ? (r->dflag | MON_DFLAG_5ECHO) : (r->dflag & ~MON_DFLAG_5ECHO));
    } else {
        s->tin_driver_echo = on;
    }
}
