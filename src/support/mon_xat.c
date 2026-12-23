/*
 * mon_xat.c - the side file NAME.TYPE.xat beside a host file. See include/ndmon/mon_xat.h.
 */
#include "mon_host_files.h"
#include "mon_path.h"
#include "ndmon/mon_xat.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h> /* strcasecmp */
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h> /* MoveFileExA: replace a file in one step */
#define strcasecmp _stricmp
#else
#include <fcntl.h>  /* open, O_EXCL */
#include <sys/file.h> /* flock: the side-file lock */
#include <unistd.h> /* close */
#endif

#include "cJSON.h" /* external/cJSON, or the parent project's cjson_objects (CMakeLists.txt) */

bool mon_xat_is_side_file(const char *name)
{
    static const char *const ENDINGS[] = {".xat", ".xat.bad", ".xat.tmp"};
    if (!name) return false;
    size_t len = strlen(name);
    for (size_t i = 0; i < sizeof ENDINGS / sizeof ENDINGS[0]; i++) {
        size_t e = strlen(ENDINGS[i]);
        if (len > e && strcasecmp(name + len - e, ENDINGS[i]) == 0) return true;
    }
    return false;
}

int mon_xat_path(const char *host_path, char *out, size_t n)
{
    int w = snprintf(out, n, "%s.xat", host_path);
    return (w < 0 || (size_t)w >= n) ? -1 : 0;
}

/* The whole file in memory, ended by a NUL; NULL when it cannot be read. */
static char *read_whole_file(const char *path, int *missing)
{
    MonHostFile *f = NULL;
    char *buf = NULL;
    uint64_t n = 0;
    const int opened = mon_hf_open(path, "rb", &f) == 0;
    if (missing) *missing = !opened && !mon_host_not_plain(path);
    if (!opened) return NULL;
    if (mon_hf_size(f, &n) == 0 && n < (uint64_t)SIZE_MAX) {
        buf = malloc((size_t)n + 1);
        if (buf && n && mon_hf_pread(f, 0, buf, (size_t)n) != (long)n) {
            free(buf);
            buf = NULL;
        }
        if (buf) buf[n] = '\0';
    }
    mon_hf_close(f);
    return buf;
}

cJSON *mon_json_load_file(const char *path, int *missing)
{
    char *text = read_whole_file(path, missing);
    cJSON *root;
    if (!text) return NULL;
    root = cJSON_Parse(text);
    free(text);
    return root;
}

/* tmp_path made new and open for writing, mode 0600. NULL when it cannot be made. */
static FILE *open_private(const char *tmp_path)
{
#ifdef _WIN32
    return mon_host_open(tmp_path, "wb");
#else
    FILE *f;
    int fd;
    remove(tmp_path); /* a left-over one keeps its own mode; O_EXCL below sees one still there */
    fd = open(tmp_path, O_WRONLY | O_CREAT | O_EXCL, S_IRUSR | S_IWUSR);
    if (fd < 0) return NULL;
    f = fdopen(fd, "wb");
    if (!f) close(fd);
    return f;
#endif
}

/* USERS.JSON (mode 0600, it holds passwords): the root's own settings, not a SINTRAN file, so it is
 * written on the host directly. */
static int save_private(const char *path, const char *tmp_path, const char *text)
{
    FILE *f = open_private(tmp_path);
    int ok;
    if (!f) return 0;
    ok = fputs(text, f) >= 0 && fputc('\n', f) != EOF;
    ok = (fclose(f) == 0) && ok;
#ifdef _WIN32
    /* rename() on Windows does not replace a file that is there; MoveFileEx does, in one step */
    ok = ok && MoveFileExA(tmp_path, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
#else
    ok = ok && rename(tmp_path, path) == 0;
#endif
    if (!ok) remove(tmp_path);
    return ok;
}

static int save_json(const char *path, const char *tmp_path, const cJSON *root, int is_private)
{
    char *text = cJSON_Print(root);
    MonHostFile *f = NULL;
    size_t len;
    int ok;
    if (!text) return 0;
    if (is_private) {
        ok = save_private(path, tmp_path, text);
        free(text);
        return ok;
    }
    /* The side files and the root's JSON files through the host's file entry: written whole to
     * tmp_path, then renamed over path in one step (mon_hf_rename replaces a file that is there). */
    if (mon_hf_open(tmp_path, "wb", &f) != 0) {
        free(text);
        return 0;
    }
    len = strlen(text);
    ok = mon_hf_pwrite(f, 0, text, len) == (long)len && mon_hf_pwrite(f, len, "\n", 1) == 1;
    ok = (mon_hf_close(f) == 0) && ok;
    free(text);
    ok = ok && mon_hf_rename(tmp_path, path) == 0;
    if (!ok) (void)mon_hf_remove(tmp_path);
    return ok;
}

int mon_json_save_file(const char *path, const char *tmp_path, const cJSON *root)
{
    return save_json(path, tmp_path, root, 0);
}

int mon_json_save_private(const char *path, const char *tmp_path, const cJSON *root)
{
    return save_json(path, tmp_path, root, 1);
}

/* The side file parsed into *root (NULL when there is none). 0, or -1 with why set when it is
 * there but cannot be read or is not a JSON object. RetroIO moves such a file to .xat.bad;
 * here it is an error by name, so a half-written file is never taken as "no keys". */
static int load_side_file(const char *xat, cJSON **root, char *why, size_t why_max)
{
    int missing = 0;
    *root = mon_json_load_file(xat, &missing);
    if (!*root) {
        if (missing) return 0;
        snprintf(why, why_max, "%s is not valid JSON", xat);
        return -1;
    }
    if (!cJSON_IsObject(*root)) {
        cJSON_Delete(*root);
        *root = NULL;
        snprintf(why, why_max, "%s is not a JSON object", xat);
        return -1;
    }
    return 0;
}

/* The side file of host_path loaded: 0 with *root (NULL when there is none) and xat filled, or
 * -1 with why set. */
static int load_for(const char *host_path, char *xat, size_t xat_max, cJSON **root, char *why,
                    size_t why_max)
{
    *root = NULL;
    if (mon_xat_path(host_path, xat, xat_max) != 0) {
        snprintf(why, why_max, "the side file name of %s is too long", host_path);
        return -1;
    }
    return load_side_file(xat, root, why, why_max);
}

int mon_xat_get_bool(const char *host_path, const char *key, char *why, size_t why_max)
{
    char xat[1100];
    cJSON *root;
    if (load_for(host_path, xat, sizeof xat, &root, why, why_max) != 0) return -1;
    if (!root) return 0;
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, key);
    int rc = 0;
    if (item) {
        if (cJSON_IsTrue(item)) {
            rc = 1;
        } else if (!cJSON_IsFalse(item)) {
            snprintf(why, why_max, "%s: %s is not true or false", xat, key);
            rc = -1;
        }
    }
    cJSON_Delete(root);
    return rc;
}

int mon_xat_get_number(const char *host_path, const char *key, long *value, char *why,
                       size_t why_max)
{
    char xat[1100];
    cJSON *root;
    if (load_for(host_path, xat, sizeof xat, &root, why, why_max) != 0) return -1;
    if (!root) return 0;
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, key);
    int rc = 0;
    if (item) {
        double d = cJSON_IsNumber(item) ? item->valuedouble : 0.5;
        if (!cJSON_IsNumber(item) || d != (double)(long)d) {
            snprintf(why, why_max, "%s: %s is not a whole number", xat, key);
            rc = -1;
        } else {
            *value = (long)d;
            rc = 1;
        }
    }
    cJSON_Delete(root);
    return rc;
}

int mon_xat_get_u32(const char *host_path, const char *key, uint32_t *value, char *why,
                    size_t why_max)
{
    char xat[1100];
    cJSON *root;
    if (load_for(host_path, xat, sizeof xat, &root, why, why_max) != 0) return -1;
    if (!root) return 0;
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, key);
    int rc = 0;
    if (item) {
        double d = cJSON_IsNumber(item) ? item->valuedouble : -1.0;
        if (!(d >= 0.0 && d <= 4294967295.0) || d != (double)(uint32_t)d) {
            snprintf(why, why_max, "%s: %s is not a whole number 0 to 4294967295", xat, key);
            rc = -1;
        } else {
            *value = (uint32_t)d;
            rc = 1;
        }
    }
    cJSON_Delete(root);
    return rc;
}

int mon_xat_get_time(const char *host_path, const char *key, int64_t *value, char *why,
                     size_t why_max)
{
    char xat[1100];
    cJSON *root;
    if (load_for(host_path, xat, sizeof xat, &root, why, why_max) != 0) return -1;
    if (!root) return 0;
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, key);
    int rc = 0;
    if (item) {
        /* a double holds every whole number to 2 to the 53rd */
        const double d = cJSON_IsNumber(item) ? item->valuedouble : 0.5;
        if (!(d >= -9007199254740992.0 && d <= 9007199254740992.0) || d != (double)(int64_t)d) {
            snprintf(why, why_max, "%s: %s is not a whole number of seconds", xat, key);
            rc = -1;
        } else {
            *value = (int64_t)d;
            rc = 1;
        }
    }
    cJSON_Delete(root);
    return rc;
}

int mon_xat_host_mtime(const char *host_path, int64_t *t)
{
    MonHostStat st;
    if (mon_hf_stat(host_path, &st) != 0 || !st.exists) return -1;
    *t = st.mtime;
    return 0;
}

int mon_xat_host_unchanged(const char *host_path)
{
    char why[1200];
    int64_t kept, now;
    return mon_xat_get_time(host_path, MON_XAT_HOST_WRITTEN_KEY, &kept, why, sizeof why) == 1 &&
           mon_xat_host_mtime(host_path, &now) == 0 && now <= kept;
}

int mon_xat_host_kept(const char *host_path, char *why, size_t why_max)
{
    int64_t kept, now;
    const int r = mon_xat_get_time(host_path, MON_XAT_HOST_WRITTEN_KEY, &kept, why, why_max);
    if (r <= 0) return r;
    if (mon_xat_host_mtime(host_path, &now) != 0) {
        snprintf(why, why_max, "the host gives no time of %s", host_path);
        return -1;
    }
    return mon_xat_set_time(host_path, MON_XAT_HOST_WRITTEN_KEY, now, why, why_max);
}

int mon_xat_get_string(const char *host_path, const char *key, char *out, size_t out_max,
                       char *why, size_t why_max)
{
    char xat[1100];
    cJSON *root;
    if (load_for(host_path, xat, sizeof xat, &root, why, why_max) != 0) return -1;
    if (!root) return 0;
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(root, key);
    int rc = 0;
    if (item) {
        const char *text = cJSON_IsString(item) ? item->valuestring : NULL;
        if (!text) {
            snprintf(why, why_max, "%s: %s is not text", xat, key);
            rc = -1;
        } else if (strlen(text) >= out_max) {
            snprintf(why, why_max, "%s: %s is too long", xat, key);
            rc = -1;
        } else {
            memcpy(out, text, strlen(text) + 1);
            rc = 1;
        }
    }
    cJSON_Delete(root);
    return rc;
}

/* The side-file lock (mon_xat.h). One per process: the folder, how deep, and the handle. Not for threads: the
 * threads model (include/ndmon/mon_session.h) runs every call on one SINTRAN thread. */
static struct {
    int depth;
    char dir[1100];
#ifdef _WIN32
    HANDLE mutex;
#else
    int fd;
#endif
} s_lock;

int mon_xat_lock(const char *host_path, char *why, size_t why_max)
{
    char dir[1100];
    const char *slash;
    size_t n;
    if (mon_host_files() != mon_host_files_builtin()) return 0;
    if (!host_path || !*host_path) {
        snprintf(why, why_max, "a side-file lock with no file");
        return -1;
    }
    slash = strrchr(host_path, '/');
#ifdef _WIN32
    {
        const char *bs = strrchr(host_path, '\\');
        if (bs && (!slash || bs > slash)) slash = bs;
    }
#endif
    n = slash ? (size_t)(slash - host_path) : 1u;
    if (n == 0) n = 1; /* a file in "/" */
    if (n >= sizeof dir) {
        snprintf(why, why_max, "the folder of %s is too long for the side-file lock", host_path);
        return -1;
    }
    memcpy(dir, slash ? host_path : ".", n);
    dir[n] = '\0';
    if (s_lock.depth > 0) {
        if (strcmp(dir, s_lock.dir) != 0) {
            snprintf(why, why_max, "the side files of %s locked while those of %s are: not done", dir, s_lock.dir);
            return -1;
        }
        s_lock.depth++;
        return 0;
    }
#ifdef _WIN32
    {
        /* the mutex name: the folder in small letters, hashed (FNV-1a), as Windows folder names have no case */
        uint32_t hash = 2166136261u;
        char name[64];
        for (const char *p = dir; *p; p++) {
            char ch = *p == '\\' ? '/' : *p;
            if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
            hash = (hash ^ (uint8_t)ch) * 16777619u;
        }
        snprintf(name, sizeof name, "Local\\SINTRAN-FOLDER-LOCK-%08x", (unsigned)hash);
        s_lock.mutex = CreateMutexA(NULL, FALSE, name);
        if (!s_lock.mutex) {
            snprintf(why, why_max, "cannot make the side-file lock of %s", dir);
            return -1;
        }
        const DWORD w = WaitForSingleObject(s_lock.mutex, INFINITE);
        if (w != WAIT_OBJECT_0 && w != WAIT_ABANDONED) {
            CloseHandle(s_lock.mutex);
            snprintf(why, why_max, "cannot take the side-file lock of %s", dir);
            return -1;
        }
    }
#else
    s_lock.fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (s_lock.fd < 0) {
        snprintf(why, why_max, "cannot open the folder %s for the side-file lock", dir);
        return -1;
    }
    if (flock(s_lock.fd, LOCK_EX) != 0) {
        close(s_lock.fd);
        snprintf(why, why_max, "cannot lock the folder %s for its side files", dir);
        return -1;
    }
#endif
    memcpy(s_lock.dir, dir, n + 1);
    s_lock.depth = 1;
    return 0;
}

void mon_xat_unlock(void)
{
    if (s_lock.depth <= 0) return; /* nothing locked: a host-services entry, or a refused lock */
    if (--s_lock.depth > 0) return;
#ifdef _WIN32
    ReleaseMutex(s_lock.mutex);
    CloseHandle(s_lock.mutex);
#else
    (void)flock(s_lock.fd, LOCK_UN);
    close(s_lock.fd);
#endif
    s_lock.dir[0] = '\0';
}

/* The one writer of a side file: key set to item (taken over, freed here), or taken out when
 * item is NULL; every other key kept; written in one step; a side file left with no keys is
 * deleted; nothing is written when the key already holds the same value. */
static int set_item_locked(const char *host_path, const char *key, cJSON *item, char *xat, char *tmp,
                           size_t tmp_max, char *why, size_t why_max);

static int set_item(const char *host_path, const char *key, cJSON *item, char *why,
                    size_t why_max)
{
    char xat[1100], tmp[1110];
    if (mon_xat_lock(host_path, why, why_max) != 0) {
        cJSON_Delete(item);
        return -1;
    }
    const int rc = set_item_locked(host_path, key, item, xat, tmp, sizeof tmp, why, why_max);
    mon_xat_unlock();
    return rc;
}

/* set_item with the lock held: the side file read, changed and written by this process alone. */
static int set_item_locked(const char *host_path, const char *key, cJSON *item, char *xat, char *tmp,
                           size_t tmp_max, char *why, size_t why_max)
{
    cJSON *root;
    if (load_for(host_path, xat, 1100, &root, why, why_max) != 0) {
        cJSON_Delete(item);
        return -1;
    }
    snprintf(tmp, tmp_max, "%s.tmp", xat);
    const cJSON *old = root ? cJSON_GetObjectItemCaseSensitive(root, key) : NULL;
    if (item ? (old != NULL && cJSON_Compare(old, item, 1)) : old == NULL) {
        cJSON_Delete(item); /* already so */
        cJSON_Delete(root);
        return 0;
    }
    if (!root) root = cJSON_CreateObject();
    if (!root) {
        cJSON_Delete(item);
        snprintf(why, why_max, "no memory for %s", xat);
        return -1;
    }
    cJSON_DeleteItemFromObjectCaseSensitive(root, key);
    if (item) cJSON_AddItemToObject(root, key, item);
    int rc = 0;
    if (cJSON_GetArraySize(root) == 0) {
        if (mon_hf_remove(xat) != 0) {
            snprintf(why, why_max, "cannot delete %s", xat);
            rc = -1;
        }
    } else if (!mon_json_save_file(xat, tmp, root)) {
        snprintf(why, why_max, "cannot write %s", xat);
        rc = -1;
    }
    cJSON_Delete(root);
    return rc;
}

int mon_xat_set_bool(const char *host_path, const char *key, int value, char *why, size_t why_max)
{
    return set_item(host_path, key, value ? cJSON_CreateTrue() : NULL, why, why_max);
}

int mon_xat_set_number(const char *host_path, const char *key, long value, char *why,
                       size_t why_max)
{
    return set_item(host_path, key, cJSON_CreateNumber((double)value), why, why_max);
}

int mon_xat_set_u32(const char *host_path, const char *key, uint32_t value, char *why,
                    size_t why_max)
{
    return set_item(host_path, key, cJSON_CreateNumber((double)value), why, why_max);
}

int mon_xat_set_time(const char *host_path, const char *key, int64_t value, char *why,
                     size_t why_max)
{
    return set_item(host_path, key, cJSON_CreateNumber((double)value), why, why_max);
}

int mon_xat_set_string(const char *host_path, const char *key, const char *value, char *why,
                       size_t why_max)
{
    return set_item(host_path, key, value ? cJSON_CreateString(value) : NULL, why, why_max);
}

int mon_xat_remove(const char *host_path)
{
    char xat[1100];
    MonHostStat st;
    if (mon_xat_path(host_path, xat, sizeof xat) != 0) return -1;
    if (mon_hf_stat(xat, &st) != 0) return -1;
    if (!st.exists) return 0;
    if (!st.is_plain) return -1;   /* a device or a folder by that name: never removed */
    return mon_hf_remove(xat) == 0 ? 0 : -1;
}
