/*
 * mon_host_files.c - the file layer's paths through the host (include/ndmon/mon_host_files.h).
 * The built-in answers from host folders: the code that was in mon_path.c before.
 */
#include "mon_host_files.h"
#include "mon_file_table.h"
#include "mon_host_services.h"
#include "mon_log.h"
#include "mon_path.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <direct.h>
#include <io.h>
#include <windows.h> /* MoveFileExA */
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

/* A file at `to` is replaced in one step, on every host (POSIX rename does it; on Windows rename
 * refuses and MoveFileEx does it). */
static int builtin_rename(void* ctx, const char* from, const char* to)
{
    (void)ctx;
#ifdef _WIN32
    return MoveFileExA(from, to, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ? 0 : -1;
#else
    return rename(from, to) == 0 ? 0 : -1;
#endif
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

/* The bytes of a file in a host folder: mon_host_open's FILE* (no device opened, never waits). */
struct MonHostFile {
    FILE* f;
};

static int builtin_open(void* ctx, const char* path, const char* mode, MonHostFile** out)
{
    MonHostFile* hf;
    FILE* f;
    (void)ctx;
    *out = NULL;
    f = mon_host_open(path, mode);
    if (!f) return -1;
    hf = (MonHostFile*)malloc(sizeof *hf);
    if (!hf) {
        fclose(f);
        return -1;
    }
    hf->f = f;
    *out = hf;
    return 0;
}

static int seek_to(FILE* f, uint64_t pos)
{
#ifdef _WIN32
    return _fseeki64(f, (long long)pos, SEEK_SET);
#else
    return fseeko(f, (off_t)pos, SEEK_SET);
#endif
}

static long builtin_pread(void* ctx, MonHostFile* hf, uint64_t pos, void* buf, size_t n)
{
    size_t got;
    (void)ctx;
    if (seek_to(hf->f, pos) != 0) return -1;
    got = fread(buf, 1, n, hf->f);
    if (got < n && ferror(hf->f)) {
        clearerr(hf->f);
        return -1;
    }
    clearerr(hf->f);
    return (long)got;
}

static long builtin_pwrite(void* ctx, MonHostFile* hf, uint64_t pos, const void* buf, size_t n)
{
    (void)ctx;
    if (seek_to(hf->f, pos) != 0) return -1;
    return fwrite(buf, 1, n, hf->f) == n ? (long)n : -1;
}

static int builtin_size(void* ctx, MonHostFile* hf, uint64_t* out)
{
    struct stat st;
    (void)ctx;
    if (fflush(hf->f) != 0 || fstat(fileno(hf->f), &st) != 0) return -1;
    *out = (uint64_t)st.st_size;
    return 0;
}

static int builtin_truncate(void* ctx, MonHostFile* hf, uint64_t size)
{
    (void)ctx;
    if (fflush(hf->f) != 0) return -1;
#ifdef _WIN32
    return _chsize_s(_fileno(hf->f), (long long)size) == 0 ? 0 : -1;
#else
    return ftruncate(fileno(hf->f), (off_t)size) == 0 ? 0 : -1;
#endif
}

static int builtin_flush(void* ctx, MonHostFile* hf)
{
    (void)ctx;
    return fflush(hf->f) == 0 ? 0 : -1;
}

static int builtin_close(void* ctx, MonHostFile* hf)
{
    int r;
    (void)ctx;
    r = fclose(hf->f) == 0 ? 0 : -1;
    free(hf);
    return r;
}

static const MonDirectoryHost s_builtin = {NULL,          builtin_stat,       builtin_list, builtin_make_dir,
                                           builtin_remove_dir, builtin_remove, builtin_rename,
                                           builtin_dir_count, builtin_dir_entry,
                                           builtin_open, builtin_pread, builtin_pwrite, builtin_size,
                                           builtin_truncate, builtin_flush, builtin_close,
                                           /* host folders have no discs to enter: ENTER-DIRECTORY stops */
                                           NULL, NULL};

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
    if (mon_hf_make_parent_dir(to) != 0)   /* the new name's folder, as a new file's */
        mon_log(MON_LOG_WARN, "host rename to '%s': its folder could not be made", to);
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

/* FLOPPY-DISC-1 on the lane-2 SINTRAN III VSX/500 L07:
 * - words 0 to 15B: 245B GetNameEntry name index 1 (MON lane high probe MHNE): "FLOPPY-DISC-1'", 0, 0, 000232B,
 *   000400B, 020401B, 030656B, 001146B;
 * - words 13B, 16B and 17B: read live at D:166352B by the ND-500 lane (new-planc docs/measurements/
 *   nd500-registers-2026-12-23.md sections 28 to 30): 020401B (the flags GNFLA reads), 001145B, 177623B (ENNNT);
 * - the unit words through 177623B: unit 0 117732B (stepped at COLDE 133047B, section 29), unit 1 117735B (APPGB's
 *   244B at 051B);
 * - 244B word 2's high byte 044B: every measured answer (APPGB units 0 and 1, boots 4, 308 and 584; 022001B with
 *   name index 1). Where COLDE takes it from is not carved (B+2, 244b-colde-trace section 3.4). */
static const MonSintranDevice s_devices[] = {
    {"FLOPPY-DISC-1",
     {043114u, 047520u, 050131u, 026504u, 044523u, 041455u, 030447u, 0u,
      0u, 000232u, 000400u, 020401u, 030656u, 001146u, 001145u, 0177623u},
     2u, {0117732u, 0117735u}, 044u},
};

const MonSintranDevice* mon_sintran_device(const char* name) {
    if (!name) return NULL;
    for (size_t i = 0; i < sizeof s_devices / sizeof s_devices[0]; i++)
        if (strcmp(s_devices[i].name, name) == 0) return &s_devices[i];
    return NULL;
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

/* The folder of a file about to be made: made here, where a file is made, and nowhere a name is only looked up
 * (BUGS.md M206; mon_translate_path made it on every call up to 2026-12-24). 0 when there is none to make. */
int mon_hf_make_parent_dir(const char* path)
{
    char dir[SINTRAN_MAX_PATH];
    const size_t n = path ? strlen(path) : 0u;
    if (n == 0u || n >= sizeof dir) return 0;
    memcpy(dir, path, n + 1u);
    char* sep = strrchr(dir, '/');
#ifdef _WIN32
    char* sep2 = strrchr(dir, '\\');
    if (sep2 > sep) sep = sep2;
#endif
    if (!sep || sep == dir) return 0;
    *sep = '\0';
    if (mon_hf_exists(dir)) return 0;
    return mon_ensure_directory(dir);
}

int mon_hf_open(const char* path, const char* mode, MonHostFile** out)
{
    const MonDirectoryHost* h = mon_host_files();
    *out = NULL;
    /* w and a make the file when it is not there; its folder with it */
    if (path && mode && (mode[0] == 'w' || mode[0] == 'a') && mon_hf_make_parent_dir(path) != 0)
        mon_log(MON_LOG_WARN, "host open of '%s': its folder could not be made", path);
    return h->open ? h->open(h->ctx, path, mode, out) : missing("open", path);
}

long mon_hf_pread(MonHostFile* f, uint64_t pos, void* buf, size_t n)
{
    const MonDirectoryHost* h = mon_host_files();
    return h->pread ? h->pread(h->ctx, f, pos, buf, n) : missing("pread", NULL);
}

long mon_hf_pwrite(MonHostFile* f, uint64_t pos, const void* buf, size_t n)
{
    const MonDirectoryHost* h = mon_host_files();
    return h->pwrite ? h->pwrite(h->ctx, f, pos, buf, n) : missing("pwrite", NULL);
}

int mon_hf_size(MonHostFile* f, uint64_t* out)
{
    const MonDirectoryHost* h = mon_host_files();
    return h->size ? h->size(h->ctx, f, out) : missing("size", NULL);
}

int mon_hf_truncate(MonHostFile* f, uint64_t size)
{
    const MonDirectoryHost* h = mon_host_files();
    return h->truncate ? h->truncate(h->ctx, f, size) : missing("truncate", NULL);
}

int mon_hf_flush(MonHostFile* f)
{
    const MonDirectoryHost* h = mon_host_files();
    return h->flush ? h->flush(h->ctx, f) : missing("flush", NULL);
}

int mon_hf_close(MonHostFile* f)
{
    const MonDirectoryHost* h = mon_host_files();
    return h->close ? h->close(h->ctx, f) : missing("close", NULL);
}

int mon_hf_enter_dir(const char* name, const char* device, int unit, MonDirectoryInfo* out)
{
    const MonDirectoryHost* h = mon_host_files();
    memset(out, 0, sizeof *out);
    return h->enter_dir ? h->enter_dir(h->ctx, name, device, unit, out) : missing("enter_dir", device);
}

int mon_hf_release_dir(int index)
{
    const MonDirectoryHost* h = mon_host_files();
    return h->release_dir ? h->release_dir(h->ctx, index) : missing("release_dir", NULL);
}

/* A file's bytes through the host's entry into a stream of its own (mon_hf_open_read_stream). */
static FILE* read_stream_from_host(const char* path, const char** why)
{
    MonHostFile* hf = NULL;
    if (mon_hf_open(path, "rb", &hf) != 0)
    {
        *why = "the host has no such file (its file entry did not open it)";
        return NULL;
    }
    uint64_t size = 0;
    if (mon_hf_size(hf, &size) != 0 || size == 0 || size > (64u << 20))
    {
        (void)mon_hf_close(hf);
        *why = size > (64u << 20) ? "the file is larger than 64 MB" : "the file is empty, or the host gave no size";
        return NULL;
    }
    /* A temporary file, deleted when closed. Not fmemopen: how a glibc memory stream ends (the NUL it puts
     * after the last byte written) differs between versions, and nd100x CI lost the last byte with it. */
    FILE* f = tmpfile();
    if (f == NULL)
    {
        (void)mon_hf_close(hf);
        *why = strerror(errno);
        return NULL;
    }
    unsigned char buf[4096];
    uint64_t pos = 0;
    while (pos < size)
    {
        const size_t want = (size - pos) < sizeof buf ? (size_t)(size - pos) : sizeof buf;
        const long got = mon_hf_pread(hf, pos, buf, want);
        if (got <= 0 || fwrite(buf, 1, (size_t)got, f) != (size_t)got)
        {
            (void)mon_hf_close(hf);
            fclose(f);
            *why = "the host did not give every byte of the file";
            return NULL;
        }
        pos += (uint64_t)got;
    }
    (void)mon_hf_close(hf);
    rewind(f);
    return f;
}

FILE* mon_hf_open_read_stream(const char* path, const char** why)
{
    if (mon_host_files() != &s_builtin)
    {
        return read_stream_from_host(path, why);
    }
    errno = 0;
    FILE* f = mon_host_open(path, "rb");
    if (f == NULL)
    {
        const int open_errno = errno; /* before mon_host_not_plain's stat */
        *why = mon_host_not_plain(path) ? "not a plain file" : strerror(open_errno);
    }
    return f;
}
