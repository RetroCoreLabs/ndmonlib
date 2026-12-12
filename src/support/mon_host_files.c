/*
 * mon_host_files.c - the file layer's paths through the host (include/ndmon/mon_host_files.h).
 * The built-in answers from host folders: the code that was in mon_path.c before.
 */
#include "mon_host_files.h"
#include "mon_file_table.h"
#include "mon_host_services.h"
#include "mon_log.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#include <io.h>
#define mkdir(path, mode) _mkdir(path)
#else
#include <unistd.h>
#endif

/* ---- the built-in: host folders ---- */

static int builtin_stat(void* ctx, const char* path, MonHostStat* out)
{
    struct stat st;
    (void)ctx;
    memset(out, 0, sizeof *out);
    if (stat(path, &st) != 0) return (errno == ENOENT || errno == ENOTDIR) ? 0 : -1;
    out->exists = true;
    out->is_dir = (st.st_mode & S_IFMT) == S_IFDIR;
    out->is_plain = (st.st_mode & S_IFMT) == S_IFREG;
    out->size = out->is_plain ? (uint64_t)st.st_size : 0u;
    out->mtime = (int64_t)st.st_mtime;
    out->atime = (int64_t)st.st_atime;
    out->ctime = (int64_t)st.st_ctime;
    return 0;
}

static int builtin_list(void* ctx, const char* dir, MonHostListFn fn, void* user)
{
    DIR* d;
    const struct dirent* de;
    (void)ctx;
    d = opendir(dir);
    if (!d) return errno == ENOENT ? 1 : -1;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        if (fn(user, de->d_name) != 0) break;
    }
    (void)closedir(d);
    return 0;
}

static int builtin_make_dir(void* ctx, const char* path)
{
    struct stat st;
    (void)ctx;
    if (mkdir(path, 0755) == 0) return 0;
    /* any failure: already a folder is fine (a drive part such as C: does not give EEXIST) */
    if (stat(path, &st) == 0 && (st.st_mode & S_IFMT) == S_IFDIR) return 0;
    return -1;
}

static int builtin_remove_dir(void* ctx, const char* path)
{
    (void)ctx;
    return (rmdir(path) == 0 || errno == ENOENT) ? 0 : -1;
}

static int builtin_remove(void* ctx, const char* path)
{
    (void)ctx;
    return remove(path) == 0 ? 0 : -1;
}

static int builtin_rename(void* ctx, const char* from, const char* to)
{
    (void)ctx;
    return rename(from, to) == 0 ? 0 : -1;
}

/* Shell mode has one directory: PACK-ONE, index 0, main and default (plan-host-services.md 3.2). */
static int builtin_dir_count(void* ctx)
{
    (void)ctx;
    return 1;
}

static int builtin_dir_entry(void* ctx, int i, MonDirectoryInfo* out)
{
    (void)ctx;
    if (i != 0) return -1;
    memset(out, 0, sizeof *out);
    snprintf(out->name, sizeof out->name, "%s", "PACK-ONE");
    out->index = 0;
    out->is_main = true;
    out->is_default = true;
    return 0;
}

static const MonDirectoryHost s_builtin = {NULL,          builtin_stat,       builtin_list, builtin_make_dir,
                                           builtin_remove_dir, builtin_remove, builtin_rename,
                                           builtin_dir_count, builtin_dir_entry};

const MonDirectoryHost* mon_host_files_builtin(void)
{
    return &s_builtin;
}

const MonDirectoryHost* mon_host_files(void)
{
    const MonDirectoryHost* h = mon_host_services()->directories;
    return h ? h : &s_builtin;
}

/* An entry function the host left NULL: fail, by name. */
static int missing(const char* what, const char* path)
{
    mon_log(MON_LOG_ERROR, "host files: the host gives no %s (for '%s')", what, path ? path : "");
    return -1;
}

int mon_hf_stat(const char* path, MonHostStat* out)
{
    const MonDirectoryHost* h = mon_host_files();
    memset(out, 0, sizeof *out);
    if (!path) return -1;
    return h->stat ? h->stat(h->ctx, path, out) : missing("stat", path);
}

bool mon_hf_exists(const char* path)
{
    MonHostStat st;
    return mon_hf_stat(path, &st) == 0 && st.exists;
}

int mon_hf_list(const char* dir, MonHostListFn fn, void* user)
{
    const MonDirectoryHost* h = mon_host_files();
    if (!dir || !fn) return -1;
    return h->list ? h->list(h->ctx, dir, fn, user) : missing("list", dir);
}

int mon_hf_make_dir(const char* path)
{
    const MonDirectoryHost* h = mon_host_files();
    if (!path) return -1;
    return h->make_dir ? h->make_dir(h->ctx, path) : missing("make_dir", path);
}

int mon_hf_remove_dir(const char* path)
{
    const MonDirectoryHost* h = mon_host_files();
    if (!path) return -1;
    return h->remove_dir ? h->remove_dir(h->ctx, path) : missing("remove_dir", path);
}

int mon_hf_remove(const char* path)
{
    const MonDirectoryHost* h = mon_host_files();
    if (!path) return -1;
    return h->remove ? h->remove(h->ctx, path) : missing("remove", path);
}

int mon_hf_rename(const char* from, const char* to)
{
    const MonDirectoryHost* h = mon_host_files();
    if (!from || !to) return -1;
    return h->rename ? h->rename(h->ctx, from, to) : missing("rename", from);
}

typedef struct NameList {
    MonHostName* names;
    size_t       count;
    size_t       cap;
    int          failed;
} NameList;

static int add_name(void* user, const char* name)
{
    NameList* l = (NameList*)user;
    const size_t n = strlen(name);
    if (n >= sizeof l->names[0]) return 0; /* skipped: no SINTRAN file has a name this long */
    if (l->count == l->cap) {
        const size_t cap = l->cap ? l->cap * 2u : 64u;
        MonHostName* more = (MonHostName*)realloc(l->names, cap * sizeof *more);
        if (!more) {
            l->failed = 1;
            return 1;
        }
        l->names = more;
        l->cap = cap;
    }
    memcpy(l->names[l->count++], name, n + 1u);
    return 0;
}

int mon_hf_names(const char* dir, MonHostName** names, size_t* count)
{
    NameList l = {NULL, 0u, 0u, 0};
    int r;
    *names = NULL;
    *count = 0;
    r = mon_hf_list(dir, add_name, &l);
    if (r != 0 || l.failed) {
        free(l.names);
        return l.failed ? -1 : r;
    }
    *names = l.names;
    *count = l.count;
    return 0;
}

void mon_hf_names_free(MonHostName* names)
{
    free(names);
}

int mon_hf_dir_count(void)
{
    const MonDirectoryHost* h = mon_host_files();
    return h->dir_count ? h->dir_count(h->ctx) : missing("dir_count", NULL);
}

int mon_hf_dir_entry(int i, MonDirectoryInfo* out)
{
    const MonDirectoryHost* h = mon_host_files();
    return h->dir_entry ? h->dir_entry(h->ctx, i, out) : missing("dir_entry", NULL);
}

int mon_directory_find(const char* name, MonDirectoryInfo* out)
{
    const int n = mon_hf_dir_count();
    int count = 0;
    MonDirectoryInfo e, found;
    if (n < 0) return -1;
    memset(&found, 0, sizeof found);
    for (int i = 0; i < n; i++) {
        if (mon_hf_dir_entry(i, &e) != 0) return -1;
        const int r = mon_sintran_comps(name, e.name);
        if (r == 2) { /* exact: definitive (047515) */
            *out = e;
            return 0;
        }
        if (r == 1) { /* short: counted, the entry kept (047511 MIN ,B7) */
            count++;
            found = e;
        }
    }
    if (count == 0) return 026; /* 047464 SAA 26 */
    if (count > 1) return 027;  /* 047471 SAA 27 */
    *out = found;
    return 0;
}
