/*
 * SINTRAN III Configuration Module
 *
 * Stores configuration for SINTRAN file system emulation.
 *
 * Reference: SINTRAN III System Supervisor (ND-830003)
 */

#include "mon_config.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <ctype.h>

/* Default values */
#define DEFAULT_SINTRAN_ROOT "."
#define DEFAULT_CURRENT_USER "GUEST"
#define DEFAULT_AUTO_SCRATCH_64 1

/* Maximum lengths */
#define MAX_ROOT_PATH 512
#define MAX_USER_NAME 32

/* Static storage */
static char g_sintran_root[MAX_ROOT_PATH] = DEFAULT_SINTRAN_ROOT;
static char g_current_user[MAX_USER_NAME] = DEFAULT_CURRENT_USER;
static int g_auto_scratch_64 = DEFAULT_AUTO_SCRATCH_64;

/* ============================================================
 * SINTRAN Root Directory
 * ============================================================ */

const char* mon_config_get_sintran_root(void) {
    return g_sintran_root;
}

void mon_config_set_sintran_root(const char* path) {
    if (path && path[0] != '\0') {
        strncpy(g_sintran_root, path, MAX_ROOT_PATH - 1);
        g_sintran_root[MAX_ROOT_PATH - 1] = '\0';

        /* Remove trailing slash/backslash if present */
        size_t len = strlen(g_sintran_root);
        if (len > 1 && (g_sintran_root[len - 1] == '/' ||
                        g_sintran_root[len - 1] == '\\')) {
            g_sintran_root[len - 1] = '\0';
        }
    } else {
        strcpy(g_sintran_root, DEFAULT_SINTRAN_ROOT);
    }
}

/* ============================================================
 * Current User
 * ============================================================ */

const char* mon_config_get_current_user(void) {
    return g_current_user;
}

void mon_config_set_current_user(const char* user) {
    if (user && user[0] != '\0') {
        strncpy(g_current_user, user, MAX_USER_NAME - 1);
        g_current_user[MAX_USER_NAME - 1] = '\0';

        /* Convert to uppercase */
        for (char* p = g_current_user; *p; p++) {
            if (*p >= 'a' && *p <= 'z') {
                *p = *p - 'a' + 'A';
            }
        }
    } else {
        strcpy(g_current_user, DEFAULT_CURRENT_USER);
    }
}

/* ============================================================
 * User indexes (USER-INDEXES.TXT in the SINTRAN root, see mon_config.h)
 * ============================================================ */

/* A number as the list writes it: decimal, or octal with a B after it. */
static int parse_index(const char* s, unsigned* out) {
    char* end = NULL;
    size_t n = strlen(s);
    unsigned long v;
    if (n == 0) return 0;
    if (s[n - 1] == 'B' || s[n - 1] == 'b') {
        v = strtoul(s, &end, 8);
        if (end != s + n - 1) return 0;
    } else {
        v = strtoul(s, &end, 10);
        if (*end != '\0') return 0;
    }
    if (v > 255u) return 0;   /* one byte in the user entry */
    *out = (unsigned)v;
    return 1;
}

int mon_config_get_user_index(const char* user, unsigned* dir_index, unsigned* user_index) {
    char path[MAX_ROOT_PATH + 32];
    char line[256];
    FILE* f;
    int found = 0;
    if (!user || !user[0]) return 0;
    snprintf(path, sizeof path, "%s/USER-INDEXES.TXT", g_sintran_root);
    f = fopen(path, "r");
    if (!f) return 0;
    while (!found && fgets(line, sizeof line, f)) {
        char name[MAX_USER_NAME], d[16], u[16];
        char* hash = strchr(line, '#');
        unsigned di, ui;
        if (hash) *hash = '\0';
        if (sscanf(line, "%31s %15s %15s", name, d, u) != 3) continue;
        for (char* p = name; *p; p++) *p = (char)toupper((unsigned char)*p);
        if (strcmp(name, user) != 0) continue;
        if (!parse_index(d, &di) || !parse_index(u, &ui)) break;   /* a bad line is no answer */
        if (dir_index) *dir_index = di;
        if (user_index) *user_index = ui;
        found = 1;
    }
    fclose(f);
    return found;
}

/* ============================================================
 * Auto Scratch File 64
 * ============================================================ */

int mon_config_get_auto_scratch_64(void) {
    return g_auto_scratch_64;
}

void mon_config_set_auto_scratch_64(int enabled) {
    g_auto_scratch_64 = enabled ? 1 : 0;
}

/* ============================================================
 * Reset
 * ============================================================ */

/* ============================================================
 * Running domain (421B GetActiveSegment)
 * ============================================================ */

static MonDomainInfo g_domain;

void mon_config_set_domain(const MonDomainInfo* info) {
    memset(&g_domain, 0, sizeof g_domain);
    if (info && info->known) {
        g_domain = *info;
        g_domain.owner[sizeof g_domain.owner - 1] = '\0';
        g_domain.name[sizeof g_domain.name - 1] = '\0';
    }
}

void mon_config_get_domain(MonDomainInfo* info) {
    if (info) *info = g_domain;
}

void mon_config_reset(void) {
    strcpy(g_sintran_root, DEFAULT_SINTRAN_ROOT);
    strcpy(g_current_user, DEFAULT_CURRENT_USER);
    g_auto_scratch_64 = DEFAULT_AUTO_SCRATCH_64;
    memset(&g_domain, 0, sizeof g_domain);
}
