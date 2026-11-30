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

#include "cJSON.h"   /* external/cJSON, or the parent project's cjson_objects (CMakeLists.txt) */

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
 * Users (USERS.JSON in the SINTRAN root, see mon_config.h)
 * ============================================================ */

/* An index as the user entry holds it: one byte (directory index byte 36, user index
 * byte 37; NDInsight SINTRAN/Filesystem/on-disk-format/user-entry.md). A whole number
 * from 0 to 255, or no answer. */
static int json_index(const cJSON* item, unsigned* out) {
    double v;
    if (!cJSON_IsNumber(item)) return 0;
    v = item->valuedouble;
    if (v < 0.0 || v > 255.0 || v != (double)(unsigned)v) return 0;
    *out = (unsigned)v;
    return 1;
}

/* The whole file in memory, ended by a NUL; NULL when it cannot be read. */
static char* read_whole_file(const char* path) {
    FILE* f = fopen(path, "rb");
    char* buf = NULL;
    long n;
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) == 0 && (n = ftell(f)) >= 0 && fseek(f, 0, SEEK_SET) == 0) {
        buf = malloc((size_t)n + 1);
        if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) {
            free(buf);
            buf = NULL;
        }
        if (buf) buf[n] = '\0';
    }
    fclose(f);
    return buf;
}

int mon_config_get_user_index(const char* user, unsigned* dir_index, unsigned* user_index) {
    char path[MAX_ROOT_PATH + 32];
    char* text;
    cJSON* root;
    const cJSON* users;
    const cJSON* entry;
    int found = 0;
    if (!user || !user[0]) return 0;
    snprintf(path, sizeof path, "%s/" MON_CONFIG_USER_FILE, g_sintran_root);
    text = read_whole_file(path);
    if (!text) return 0;
    root = cJSON_Parse(text);   /* NULL for bad JSON; every step below then finds nothing */
    free(text);
    users = cJSON_GetObjectItemCaseSensitive(root, "users");
    if (!cJSON_IsArray(users)) users = NULL;
    cJSON_ArrayForEach(entry, users) {
        const cJSON* name = cJSON_GetObjectItemCaseSensitive(entry, "name");
        char upper[MAX_USER_NAME];
        size_t i;
        unsigned di, ui;
        if (!cJSON_IsString(name) || strlen(name->valuestring) >= sizeof upper) continue;
        for (i = 0; name->valuestring[i]; i++) {
            upper[i] = (char)toupper((unsigned char)name->valuestring[i]);
        }
        upper[i] = '\0';
        if (strcmp(upper, user) != 0) continue;
        /* The first entry with the name is the answer; a bad index in it is no answer. */
        if (json_index(cJSON_GetObjectItemCaseSensitive(entry, "directory_index"), &di) &&
            json_index(cJSON_GetObjectItemCaseSensitive(entry, "user_index"), &ui)) {
            if (dir_index) *dir_index = di;
            if (user_index) *user_index = ui;
            found = 1;
        }
        break;
    }
    cJSON_Delete(root);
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
