/*
 * mon_terminal_types.c - terminal types from the VTM file, the startup default, and the
 * SET-TERMINAL-TYPE / GET-TERMINAL-TYPE shell commands. See include/ndmon/mon_terminal_types.h.
 *
 * Moved here from nd500x src/frontend/nd500x/nd500x_shell.c (vtm_locate, vtm_load, vtm_name,
 * vtm_list, cmd_set_term, cmd_get_term) and from the 16B handler (the startup default), so
 * nd500x and nd100x share one copy. The reading rule and the printed text are unchanged.
 */
#include "mon_path.h"
#include "ndmon/mon_terminal_types.h"
#include "mon_session.h"
#include "ndmon/mon_config.h"
#include "ndmon/mon_terminal_state.h"

#include <ctype.h>
#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* Startup default when no environment variable names one: 6, "DEC VT100 (80 columns)" in
 * DDBTABLES-G06:VTM (extracted from the vendor floppy ND-disk-00047.img). Why 6: the console
 * bytes reach a host terminal, and host terminals speak VT100. The lists DIFFER between
 * DDBTABLES variants (G06 lists 6, 131, 132, 134, 135; another seen variant goes 3 -> 11 with
 * no 6); type 2 (Teletype ASR 33) is in every variant seen. */
#define MON_TERMINAL_TYPE_FALLBACK 6

int mon_vtm_parse(const unsigned char *buf, size_t n, MonVtmList *out)
{
    out->count = 0;
    size_t i = 0;
    while (i < n && out->count < MON_VTM_MAX) {
        /* Entry = start-of-number, 1..3 digits, ':', space(s), name terminated by a run of
         * 2+ spaces or a control byte (the column padding). */
        int at_start = (i == 0) || buf[i - 1] == ' ' || buf[i - 1] < 32;
        if (at_start && isdigit(buf[i])) {
            size_t j = i;
            while (j < n && isdigit(buf[j])) j++;
            if (j < n && buf[j] == ':' && (j - i) <= 3) {
                int num = 0;
                for (size_t d = i; d < j; d++) num = num * 10 + (buf[d] - '0');
                size_t k = j + 1;
                while (k < n && buf[k] == ' ') k++;
                size_t m = k;
                while (m < n && buf[m] >= 32) {
                    if (buf[m] == ' ' && m + 1 < n && buf[m + 1] == ' ') break;
                    m++;
                }
                size_t len = m - k;
                while (len > 0 && buf[k + len - 1] == ' ') len--;
                if (len > 0 && len < MON_VTM_NAME_MAX && k < n && isalpha(buf[k])) {
                    out->num[out->count] = num;
                    memcpy(out->name[out->count], &buf[k], len);
                    out->name[out->count][len] = '\0';
                    out->count++;
                }
                i = m;
                continue;
            }
        }
        i++;
    }
    return out->count;
}

int mon_vtm_load_file(const char *path, MonVtmList *out)
{
    out->count = 0;
    FILE *f = mon_host_open(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 8 * 1024 * 1024) {
        fclose(f);
        return -1;
    }
    unsigned char *buf = (unsigned char *)malloc((size_t)sz);
    if (!buf) {
        fclose(f);
        return -1;
    }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) {
        free(buf);
        return -1;
    }
    int count = mon_vtm_parse(buf, (size_t)sz, out);
    free(buf);
    snprintf(out->path, sizeof out->path, "%s", path);
    return count;
}

int mon_vtm_locate(char *out, size_t n)
{
    const char *root = mon_config_get_sintran_root();
    const char *user = mon_config_get_current_user();
    if (!root || !*root) root = ".";
    char dirs[2][1024];
    snprintf(dirs[0], sizeof dirs[0], "%s/%s", root, (user && *user) ? user : "SYSTEM");
    snprintf(dirs[1], sizeof dirs[1], "%s/SYSTEM", root);
    for (int d = 0; d < 2; d++) {
        DIR *dp = opendir(dirs[d]);
        if (!dp) continue;
        struct dirent *e;
        while ((e = readdir(dp)) != NULL) {
            const char *dot = strrchr(e->d_name, '.');
            if (dot && strcasecmp(dot, ".VTM") == 0) {
                snprintf(out, n, "%s/%s", dirs[d], e->d_name);
                closedir(dp);
                return 1;
            }
        }
        closedir(dp);
    }
    return 0;
}


void mon_vtm_invalidate(void)
{
    mon_system()->vtm_loaded = 0;
}

const MonVtmList *mon_vtm_current(void)
{
    if (!mon_system()->vtm_loaded) {
        mon_system()->vtm.count = 0;
        mon_system()->vtm.path[0] = '\0';
        char path[1024];
        if (mon_vtm_locate(path, sizeof path) && mon_vtm_load_file(path, &mon_system()->vtm) < 0) {
            mon_system()->vtm.count = 0;
            mon_system()->vtm.path[0] = '\0';
        }
        mon_system()->vtm_loaded = 1;
    }
    return &mon_system()->vtm;
}

const char *mon_vtm_name(int type)
{
    const MonVtmList *v = mon_vtm_current();
    for (int i = 0; i < v->count; i++) {
        if (v->num[i] == type) return v->name[i];
    }
    return NULL;
}

void mon_vtm_print_list(FILE *out)
{
    const MonVtmList *v = mon_vtm_current();
    if (v->count <= 0) {
        fprintf(out, "No terminal-type table found - expected a *.VTM file under the SINTRAN\n");
        fprintf(out, "root (%s), in the current user's directory or SYSTEM.\n",
                mon_config_get_sintran_root());
        return;
    }
    fprintf(out, "Terminal types are (from %s):\n", v->path);
    for (int i = 0; i < v->count; i++) {
        fprintf(out, "%4d: %-34.34s", v->num[i], v->name[i]);
        if ((i & 1) || i == v->count - 1) fprintf(out, "\n");
    }
}

int32_t mon_terminal_type_default(void)
{
    const char *e = getenv("NDMON_TERMINAL_TYPE");
    if (!e || !*e) e = getenv("ND500X_TERMINAL_TYPE");
    if (e && *e) return (int32_t)strtol(e, NULL, 0);
    return MON_TERMINAL_TYPE_FALLBACK;
}

void mon_shell_set_terminal_type(FILE *out, int argc, char **argv, uint32_t device)
{
    if (argc < 2) {
        mon_vtm_print_list(out);
        return;
    }
    const char *last = argv[argc - 1];
    if (!isdigit((unsigned char)last[0])) { /* e.g. "list" / "?" -> show list */
        mon_vtm_print_list(out);
        return;
    }
    int type = (int)strtol(last, NULL, 0);
    /* The same place MON 17B writes and MON 16B reads, so a program that asks for its
     * terminal type sees exactly what was set here. */
    mon_set_terminal_type(device, type);
    int stored = (int)mon_get_terminal_type(device);
    const char *name = mon_vtm_name(stored);
    if (name) {
        fprintf(out, "Terminal type set to %d (%s).\n", stored, name);
    } else {
        fprintf(out, "Terminal type set to %d (not in the VTM list).\n", stored);
    }
}

void mon_shell_get_terminal_type(FILE *out, uint32_t device)
{
    int type = (int)mon_get_terminal_type(device);
    const char *name = mon_vtm_name(type);
    if (name) {
        fprintf(out, "TERMINAL TYPE: %d (%s)\n", type, name);
    } else {
        fprintf(out, "TERMINAL TYPE: %d\n", type);
    }
}
