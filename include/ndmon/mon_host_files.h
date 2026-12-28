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
 * rename), and the bytes of a file (open, pread, pwrite, size, truncate, flush, close). The file
 * table and the handlers still read and write open files through mon_host_open's FILE*; moving them
 * onto these calls is the next step of the plan (nd-lang docs/entered-directories-2026-12-18.md
 * section 5 step 2).
 */
#ifndef NDMON_MON_HOST_FILES_H
#define NDMON_MON_HOST_FILES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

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

/* An open file, as the host keeps it (a host folder's file, a file in a mounted disc image). Only the host
 * looks inside. */
typedef struct MonHostFile MonHostFile;

/* One entered directory, as the host gives it (plan-host-services.md section 3.2). */
/* The largest directory size the emulated counts allow, in pages: 2^30 - 1 = 07777777777B. Read in the L07 carve
 * (NDInsight file-system-s3fs routines/141531-DIRST/README.md): DIRECTORY-STATISTICS keeps the size as a double
 * word and finds its bit-file blocks by shifting it left 2 and taking the high word (141715B-141722B), so a size of
 * 2^30 or more would wrap there. GetNameEntry (245B) gives the size as a double word (entry words 8 and 9). The
 * numbers are printed by MDDEC (S3FS 040521B), which steps through nine double words (SAT 22, AAX 2); the words at
 * DPT10 010034B in the S3IDPIT carve are 10^9 down to 10^1, so ten digits, and 2^30 - 1 has ten. NOT READ: which
 * segment is mapped at 010034B while DIRST runs, and whether MDDEC prints the number as signed. */
#define MON_DIRECTORY_MAX_PAGES 07777777777u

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
    /* The directory's size in pages, as DIRECTORY-STATISTICS prints it after OUT OF (lane 2: 36945 for PACK-ONE on
     * DISC-75MB-1). SINTRAN takes it from the directory (GSIZE, L07 S3FS DIRST 141665B). A folder root has no disc,
     * so the host gives the size set for the root (sintranx: SINTRANX/settings/PACK.json, the owner's decision
     * 2026-12-21). 0: the host gives none, and DIRECTORY-STATISTICS stops by name. */
    uint32_t size_pages;
    /* A directory on a SINTRAN disc image (floppy or SCSI hard disc): the counts DIRECTORY-STATISTICS prints, read by
     * the host from the image itself (the owner's decision 2026-12-26). SINTRAN takes them from the directory and its
     * bit file (DIRST 141531B, L07 S3FS): pages_unreserved the count the directory keeps (field 23B), pages_unused the
     * 0 bits of the bit file over pages 0 to size_pages-1, largest_free_area the longest run of 0 bits; size_pages
     * above is the fourth number. Lane 2, boot 129, floppy 210691D04-XX-01D: 1, 304, 616, 200.
     * has_disc_counts false: the host gives none. A folder root keeps sintranx's own counts (BUGS M174), any other
     * directory stops by name. */
    bool     has_disc_counts;
    uint32_t pages_unreserved;
    uint32_t pages_unused;
    uint32_t largest_free_area;
    /* A directory on a SINTRAN disc image other than the main one: its own record on the disc, bytes 2016 to 2047
     * of its first page as 16 big-endian words, read by the host from the image (the owner's answer to Question
     * 67, 2026-12-28). 244B GetDirEntry gives them as its words 5 to 20 (lane 2: APPGB, boots 4, 308 and 584,
     * byte-equal to the floppy images). Words 0 to 4 and A are SINTRAN's own and are worked out in ndmonlib from
     * the device-name entry (mon_sintran_device). has_dir_record false: the host gives none, and 244B stops by
     * name (BUGS M207). */
    bool     has_dir_record;
    uint16_t dir_record[16];
    /* The name index 243B GetDirNameIndex gives in A: SINTRAN's number for the device name (DISC-75MB-1,
     * FLOPPY-DISC-1, DISC-SCSI-1 ...), not for the unit. Measured on lane 2 (nd-lang probes MONFK and MONFK2, the
     * ND-500 lane, 2026-12-24): the main pack's device 0, then 1, 2 ... in the order the device names were first
     * entered (floppies first: FLOPPY-DISC-1 1, DISC-SCSI-1 2; DISC-SCSI-1 first: DISC-SCSI-1 1, FLOPPY-DISC-1 2);
     * both floppy units share one. A refused ENTER-DIRECTORY takes its number too (probe run r1: FLOPPY-DISC-1 unit 1
     * with DEVICE ERROR first, so FLOPPY-DISC-1 became 1 and DISC-SCSI-1 2), and a cold start counts again from 1
     * (runs ra and rb on one pack: the order of entering decided both times). has_name_index false: the host gives
     * none, and 243B stops by name. */
    bool has_name_index;
    int  name_index;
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
    /* 0 renamed, -1 not. A file at `to` is replaced in one step. */
    int (*rename)(void* ctx, const char* from, const char* to);
    /* The entered directories: how many (-1 cannot tell), and entry i of them (0, -1 no such). */
    int (*dir_count)(void* ctx);
    int (*dir_entry)(void* ctx, int i, MonDirectoryInfo* out);
    /* The bytes of a file (nd-lang docs/entered-directories-2026-12-18.md section 4; plan-host-services.md
     * step 3). mode is an fopen mode ("rb", "r+b", "wb", "w+b", "ab"). open: 0 and *out, -1 not opened (not
     * there for "r", a device, no rights). pread / pwrite at a byte position: the bytes moved (fewer than n at
     * the end of the file for pread, 0 at or past it), -1 failed. size: 0 and *out. truncate: set the size.
     * flush: the bytes written reach the file. close: 0, -1 (the handle is gone either way). */
    int  (*open)(void* ctx, const char* path, const char* mode, MonHostFile** out);
    long (*pread)(void* ctx, MonHostFile* f, uint64_t pos, void* buf, size_t n);
    long (*pwrite)(void* ctx, MonHostFile* f, uint64_t pos, const void* buf, size_t n);
    int  (*size)(void* ctx, MonHostFile* f, uint64_t* out);
    int  (*truncate)(void* ctx, MonHostFile* f, uint64_t size);
    int  (*flush)(void* ctx, MonHostFile* f);
    int  (*close)(void* ctx, MonHostFile* f);
    /* ENTER-DIRECTORY (nd-lang docs/entered-directories-2026-12-18.md section 3): the disc mounted in `device`
     * unit `unit` made an entered directory; name empty: the disc's own name. The host keeps the list (dir_count,
     * dir_entry), gives the directory its index and its host_root. 0 and *out filled; an SINTRAN error code
     * (octal, above 0: 030 NO SUCH DEVICE NAME, 033 NO SUCH LOGICAL UNIT, 034 UNIT OCCUPIED, 040 DIRECTORY NOT
     * ON SPECIFIED UNIT, 0141 TRANSFER ERROR, ...) that the command prints; -1 the host cannot tell. */
    int  (*enter_dir)(void* ctx, const char* name, const char* device, int unit, MonDirectoryInfo* out);
    /* RELEASE-DIRECTORY of the entered directory with this index: 0 gone from the list, -1 not. */
    int  (*release_dir)(void* ctx, int index);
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
/* The folder a file is about to be made in, made when it is not there (0 also when there is none to make).
 * Called where a file is made: mon_hf_open with w or a, mon_hf_rename, mon_file_create_private. Making a host
 * path (mon_translate_path) makes no folder (BUGS.md M206). */
int  mon_hf_make_parent_dir(const char* path);
int  mon_hf_remove_dir(const char* path);
int  mon_hf_remove(const char* path);
int  mon_hf_rename(const char* from, const char* to);
int  mon_hf_dir_count(void);
int  mon_hf_dir_entry(int i, MonDirectoryInfo* out);

/* SINTRAN's device-name entry for one device name, as the generated L07 system on lane 2 holds it: words 0 to 17B,
 * and the word found through word 17B for each unit. It is SINTRAN's own data (not on any disc), taken from the
 * running system, each value with where it was read. 244B GetDirEntry works its words 0 to 4 and A out from it, as
 * COLDE, GDIEN and GNFLA do (new-planc docs/measurements/244b-colde-trace-2026-12-26.md). Only FLOPPY-DISC-1 is
 * measured; any other name gives NULL and the caller stops by name (BUGS M207). */
typedef struct MonSintranDevice {
    const char* name;        /* the device name, e.g. FLOPPY-DISC-1 */
    uint16_t    entry[16];   /* the device-name entry, words 0 to 17B */
    unsigned    units;       /* the units measured */
    uint16_t    unit_word[2];/* the word at (entry word 17B) + unit, 244B's word 4 */
    uint8_t     dir_w2_high; /* 244B word 2's high byte (measured; where SINTRAN takes it from is not carved) */
} MonSintranDevice;

const MonSintranDevice* mon_sintran_device(const char* name);

/* The bytes of a file through mon_host_files(), as the entry's functions answer. A file is closed through
 * the same entry it was opened with: the host-services table is set once at start. */
int  mon_hf_open(const char* path, const char* mode, MonHostFile** out);
long mon_hf_pread(MonHostFile* f, uint64_t pos, void* buf, size_t n);
long mon_hf_pwrite(MonHostFile* f, uint64_t pos, const void* buf, size_t n);
int  mon_hf_size(MonHostFile* f, uint64_t* out);
int  mon_hf_truncate(MonHostFile* f, uint64_t size);
int  mon_hf_flush(MonHostFile* f);
int  mon_hf_close(MonHostFile* f);
/* A file to read, as a stdio stream, opened the way ndmonlib opens files (sintranx BUGS S113): with the
 * host's own entry its bytes are read whole through mon_hf_open / mon_hf_pread into a stream of their own
 * (a program on an entered disc image has no host folder); with the built-in, mon_host_open (a FIFO, a
 * socket or a device is not opened). NULL: not opened, *why the reason. The program loaders of nd100x
 * and nd500x open their files with it. */
FILE* mon_hf_open_read_stream(const char* path, const char** why);
/* ENTER-DIRECTORY and RELEASE-DIRECTORY through the entry, as its functions answer. */
int  mon_hf_enter_dir(const char* name, const char* device, int unit, MonDirectoryInfo* out);
int  mon_hf_release_dir(int index);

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
