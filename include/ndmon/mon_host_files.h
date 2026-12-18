/*
 * mon_host_files.h - the files and folders under the SINTRAN root, as the host gives them.
 *
 * ndmonlib does no host file work of its own for SINTRAN files: it asks the host through the
 * directories entry of the host-services table (mon_host_services.h). The host decides what a
 * path is - a host folder, a folder inside an .IMG disc image, another system - so sintranx answers
 * from its VFS. With no entry set (nd100x/nd500x shell mode) the built-in answers from host folders,
 * as before. Design and the owner's rule behind it: docs/plan-host-services.md section 3.
 *
 * A path is the one mon_translate_path makes: the SINTRAN root, the user, the file name.
 *
 * This first part covers what is done to a path (is it there, list a folder, make, remove,
 * rename). Bytes of an open file still go through mon_host_open's FILE*; moving those is the next
 * step of the plan.
 */
#ifndef NDMON_MON_HOST_FILES_H
#define NDMON_MON_HOST_FILES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* What is at a path. */
typedef struct MonHostStat {
    bool     exists;   /* something is there */
    bool     is_dir;   /* a folder */
    bool     is_plain; /* a plain file (not a folder, device, FIFO or socket) */
    uint64_t size;     /* bytes, for a plain file */
    int64_t  mtime;    /* last written, seconds since 1970 UTC */
    int64_t  atime;    /* last read */
    int64_t  ctime;    /* the host's change time (POSIX st_ctime), used as the SINTRAN created date */
} MonHostStat;

/* One name in a folder (never "." or ".."). Nonzero: stop listing. */
typedef int (*MonHostListFn)(void* user, const char* name);

/* One entered directory, as the host gives it (plan-host-services.md section 3.2). */
typedef struct MonDirectoryInfo {
    char name[64];   /* the directory name, e.g. PACK-ONE */
    int  index;      /* the directory index SINTRAN gives it */
    bool is_main;    /* the main directory */
    bool is_default; /* the default directory */
    bool read_only;
    /* The disc the directory is on, as LIST-DIRECTORIES-ENTERED prints it ("DIR INDEX 0 : DISC-75MB-1 UNIT 0 :
     * PACK-ONE" on lane 2, nd-lang probe MPBU, docs/measurements/lane-b-round8-2026-12-14.md section 2). An empty
     * device means the host gives none, and a command that needs it stops by name: what sintranx's own pack is
     * called is the owner's decision (BUGS M153). The built-in gives none. */
    char device[32]; /* the device name, e.g. DISC-75MB-1 */
    int  unit;       /* its unit number */
    /* The host folder the directory's users are in: "<host_root>/<USER>/<NAME>.<TYPE>". Empty: the SINTRAN
     * root (mon_config_get_sintran_root), as for the main directory. A directory on a mounted disc image gets
     * a folder of its own from the host (nd-lang docs/entered-directories-2026-12-18.md section 4 (a)). */
    char host_root[256];
} MonDirectoryInfo;

/* The host's answers. Every function is needed when the entry is set; one left NULL makes that
 * operation fail (-1) with a log line naming it - never a made-up answer. */
typedef struct MonDirectoryHost {
    void* ctx;
    /* 0: out filled (out->exists false when nothing is there); -1: cannot tell. */
    int (*stat)(void* ctx, const char* path, MonHostStat* out);
    /* Each name in folder dir: 0 listed (or stopped by fn), 1 no such folder, -1 cannot read. */
    int (*list)(void* ctx, const char* dir, MonHostListFn fn, void* user);
    /* One folder (its parent is there): 0 made or already a folder, -1 not. */
    int (*make_dir)(void* ctx, const char* path);
    /* An empty folder: 0 removed or not there, -1 not. */
    int (*remove_dir)(void* ctx, const char* path);
    /* A file: 0 removed, -1 not (also when not there). */
    int (*remove)(void* ctx, const char* path);
    /* 0 renamed, -1 not. */
    int (*rename)(void* ctx, const char* from, const char* to);
    /* The entered directories: how many (-1 cannot tell), and entry i of them (0, -1 no such). */
    int (*dir_count)(void* ctx);
    int (*dir_entry)(void* ctx, int i, MonDirectoryInfo* out);
} MonDirectoryHost;

/* The built-in: host folders (shell mode). A host may call these for paths it keeps in folders. */
const MonDirectoryHost* mon_host_files_builtin(void);

/* The entry in use: the host-services table's, else the built-in. Never NULL. */
const MonDirectoryHost* mon_host_files(void);

/* The operations through mon_host_files(); same answers as the entry's functions. */
int  mon_hf_stat(const char* path, MonHostStat* out);
bool mon_hf_exists(const char* path); /* false also when the host cannot tell */
int  mon_hf_list(const char* dir, MonHostListFn fn, void* user);
int  mon_hf_make_dir(const char* path);
int  mon_hf_remove_dir(const char* path);
int  mon_hf_remove(const char* path);
int  mon_hf_rename(const char* from, const char* to);
int  mon_hf_dir_count(void);
int  mon_hf_dir_entry(int i, MonDirectoryInfo* out);

/* A directory name as typed, whole or short, to its directory: GDIRI (L07 006-S3FS @047402). Each
 * entered directory is compared with COMPS (041552, mon_sintran_comps); an exact match is taken at
 * once (047515), short matches are counted (047511). Returns 0 with out filled; 026 (octal, DIRECTORY
 * NOT ENTERED) when nothing matched; 027 (octal, AMBIGUOUS DIRECTORY NAME) when more than one short
 * match did (047462-047472); -1 when the host gives no list. */
int  mon_directory_find(const char* name, MonDirectoryInfo* out);

/* The names in folder dir, from the host's list, in the order it gives them (never "." or ".."):
 * 0 and *names (free with mon_hf_names_free), 1 no such folder (*names NULL, *count 0), -1 cannot
 * read or out of memory. Names longer than 255 bytes are skipped (no SINTRAN file has one). */
typedef char MonHostName[256];
int  mon_hf_names(const char* dir, MonHostName** names, size_t* count);
void mon_hf_names_free(MonHostName* names);

#ifdef __cplusplus
}
#endif

#endif
