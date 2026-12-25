/*
 * mon_xat.h - the side file NAME.TYPE.xat beside a host file: one flat JSON object of keys,
 * shared with RetroIO and RetroCommander (sibling repositories).
 *
 * The rules, as RetroIO keeps them (RetroIO SideFile.cs, XatSidecar.cs, NdfsPropertyBagKeys.cs;
 * nd-lang docs/file-rights-xat-analysis.md):
 *   - the side file of <dir>/NAME.TYPE is <dir>/NAME.TYPE.xat, written in lower case;
 *   - one JSON object, key to value; every key this library does not own is kept when it
 *     changes one (other programs keep ndfs.*, acorn.*, rights* there);
 *   - a change is written to NAME.TYPE.xat.tmp first, which then takes the place of the side
 *     file in one step, so a reader never sees half a file;
 *   - an object left with no keys deletes the side file;
 *   - a file name that ends in .xat, .xat.bad or .xat.tmp is a side file, never a SINTRAN
 *     file: every directory walk skips it (mon_xat_is_side_file).
 *
 * The one key ndmonlib owns so far: ndfs.parity (MON_XAT_PARITY_KEY), JSON true when SINTRAN
 * keeps the file with even parity in bit 7 and the host copy is plain 7-bit text. The file
 * layer (mon_file_table.c) adds the bit on every read and strips it on every write of such a
 * file; ndparity FLAG and UNFLAG (mon_parity.c) set and clear it.
 */
#ifndef NDMON_MON_XAT_H
#define NDMON_MON_XAT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* RetroIO NdfsPropertyBagKeys.Parity: the file is stored with even parity in bit 7 on
 * SINTRAN, the host copy without it. JSON true when set; no key when not. */
#define MON_XAT_PARITY_KEY "ndfs.parity"

/* RetroIO NdfsPropertyBagKeys.PagesInFile: the pages the file holds on the pack (object entry
 * bytes 52-55). Set by CreateFile for a contiguous file (mon_file_create_pages) and given back
 * to the owner when the file is deleted (mon_file_release_pages). */
#define MON_XAT_PAGES_IN_FILE_KEY "ndfs.pages_in_file"

/* The file's dates and open count, with RetroIO's keys (NdfsPropertyBagKeys): the packed ND date
 * words of the object entry (bytes 40-51; 0 = no date) and its total open count (bytes 38-39), as
 * JSON numbers. Written when ndmonlib makes a file and kept by every open (mon_file_table.c);
 * a file without them (put into the host folder by hand) gets them at its first open: created and
 * written from the host's date, read 0, count 0, then the open counts. */
#define MON_XAT_DATE_CREATED_KEY   "ndfs.date_created"
#define MON_XAT_LAST_READ_KEY      "ndfs.last_read_date"
#define MON_XAT_LAST_WRITE_KEY     "ndfs.last_write_date"
#define MON_XAT_OPEN_COUNT_KEY     "ndfs.total_open_count"
/* The true host times behind those dates, in Unix seconds (UTC), as JSON numbers: the time the
 * file was made (a file ndmonlib made, or the host time a hand-placed file had at its first open),
 * and the host file's modification time when ndmonlib last opened it or closed its own write. A
 * modification time later than the second is an edit on the host: the next open counts it as a
 * write. The SINTRAN date words cannot tell the host date (30 years back, 6 bits of year). */
#define MON_XAT_HOST_CREATED_KEY   "ndfs.host_created"
#define MON_XAT_HOST_WRITTEN_KEY   "ndfs.host_written"
/* RetroIO NdfsPropertyBagKeys.FileTypeFlags: object entry bytes 28-29 (FILETYPE_ bits). Read
 * only; ndmonlib does not write it. */
#define MON_XAT_FILE_TYPE_FLAGS_KEY "ndfs.file_type_flags"
/* ndmonlib's own: true from the making of a file (which holds no page yet) until its first open for write or an
 * edit on the host. While true, a file that is not contiguous and holds 0 bytes holds 0 pages: the one case where
 * an indexed file's pages are known (BUGS.md M48). */
#define MON_XAT_NO_PAGE_YET_KEY "ndmon.no_page_yet"
/* A file on a mounted disc (served by the host, sintranx sx_discs.c): the disc entry's pages in the file, in
 * pages of 2048 bytes, any file type. Read only. Its presence marks the file as one whose pages the disc knows:
 * ndmonlib takes them from here and writes no ndmon.no_page_yet for it. */
#define MON_XAT_DISC_PAGES_KEY "ndfs.disc_pages_in_file"
/* ndmonlib's own: true when a write left a whole page out of the file and no write gave it back before the close.
 * The file's pages are then not its bytes rounded up, and no record of which pages it holds is kept, so
 * ndfs.pages_in_file is taken out and the pages stay not known from then on (store_written_pages). */
#define MON_XAT_PAGE_LEFT_OUT_KEY "ndmon.page_left_out"
/* ndmonlib's own: object entry word 17B (bytes 30-31) of a disc file, as 216B SetObjectEntry last wrote it. SINTRAN
 * keeps the caller's word there (DWOBJ ,X 45B; nd-lang probe M2SOF case 17, MON lane low's boot 128, 2026-12-25: 0 to
 * 1, and 215B gave 1 after). No key: 0, as every disc file ndmonlib makes. A JSON number. */
#define MON_XAT_OBJECT_WORD_17_KEY "ndmon.object_word_17"

/* True for a host file name (with or without a folder part) that ends in .xat, .xat.bad or
 * .xat.tmp, in any case. */
bool mon_xat_is_side_file(const char *name);

/* The side file of a host file: host_path followed by ".xat". 0, or -1 when out is too small. */
int mon_xat_path(const char *host_path, char *out, size_t n);

/* A boolean key of the side file of host_path. Returns 1 when the key is JSON true; 0 when it
 * is false, not there, or there is no side file; -1 with why set when the side file cannot be
 * read, is not a JSON object, or holds the key as anything but true or false. */
int mon_xat_get_bool(const char *host_path, const char *key, char *why, size_t why_max);

/* Sets the key to JSON true (value not 0) or takes it out (value 0) in the side file of
 * host_path, keeping every other key. A side file left with no keys is deleted. Nothing is
 * written when nothing changes. Returns 0, or -1 with why set (the side file there is not a
 * JSON object, or it could not be written). */
int mon_xat_set_bool(const char *host_path, const char *key, int value, char *why, size_t why_max);

/* A number key: 1 and *value when it is there; 0 when it is not or there is no side file; -1
 * with why set when the side file cannot be read or the key is not a whole JSON number. */
int mon_xat_get_number(const char *host_path, const char *key, long *value, char *why,
                       size_t why_max);

/* A number key that is an unsigned 32-bit word (the packed ND dates, the open count): as
 * mon_xat_get_number, also where long has 32 bits (Windows). -1 also for a number outside
 * 0 to 4294967295. */
int mon_xat_get_u32(const char *host_path, const char *key, uint32_t *value, char *why,
                    size_t why_max);
int mon_xat_set_u32(const char *host_path, const char *key, uint32_t value, char *why,
                    size_t why_max);

/* A number key that is a host time in Unix seconds (may be before 1970): as mon_xat_get_number,
 * also where long has 32 bits. */
int mon_xat_get_time(const char *host_path, const char *key, int64_t *value, char *why,
                     size_t why_max);
int mon_xat_set_time(const char *host_path, const char *key, int64_t value, char *why,
                     size_t why_max);

/* The host file's modification time in Unix seconds. 0, or -1 when there is no such file. */
int mon_xat_host_mtime(const char *host_path, int64_t *t);

/* 1 when the side file keeps a MON_XAT_HOST_WRITTEN_KEY and the host file is not changed after it:
 * a write of ndmonlib's own may then be followed by mon_xat_host_kept. */
int mon_xat_host_unchanged(const char *host_path);

/* After a write of ndmonlib's own, the host file closed: the kept time becomes the host file's
 * modification time, read back from the file system (so a coarse one gives back what it kept).
 * Nothing is done for a file with no kept time. 0, or -1 with why set. */
int mon_xat_host_kept(const char *host_path, char *why, size_t why_max);

/* A text key copied into out: 1 when it is there; 0 when it is not or there is no side file;
 * -1 with why set when the side file cannot be read, or the key is not text or does not fit. */
int mon_xat_get_string(const char *host_path, const char *key, char *out, size_t out_max,
                       char *why, size_t why_max);

/* A number or text key set (text NULL takes it out), every other key kept, the same way as
 * mon_xat_set_bool. Returns 0, or -1 with why set. */
int mon_xat_set_number(const char *host_path, const char *key, long value, char *why,
                       size_t why_max);
int mon_xat_set_string(const char *host_path, const char *key, const char *value, char *why,
                       size_t why_max);

/* One change of side files at a time over every process that shares the SINTRAN root (nd-lang BUGS B39). On
 * SINTRAN III one system keeps the object entry, so two programs that open the same file are both counted; here
 * each emulator is its own process and the side file is the object entry they share, so a read-change-write of
 * it is held against the others: mon_xat_lock before the first read, mon_xat_unlock after the last write.
 * The lock is on the folder that holds host_path (flock on POSIX, a named mutex on Windows), held by this process
 * until the last unlock; a lock inside a lock of the same folder only counts up. A lock of another folder inside
 * one is refused (-1, why says so): nothing needs it, and two processes taking two folders in opposite order
 * would wait on each other. With a host-services directory entry set (sintranx) the host's paths need not be
 * folders and every call already runs on one SINTRAN thread: nothing is locked, 0. 0 locked, -1 not (why). */
int mon_xat_lock(const char *host_path, char *why, size_t why_max);
void mon_xat_unlock(void);

/* Deletes the side file of host_path (the file itself was deleted). 0 when it is gone or was
 * never there, -1 when it could not be deleted. */
int mon_xat_remove(const char *host_path);

/* JSON files written in one step, for the side files and USERS.JSON (mon_config.c). */
struct cJSON;

/* The file at path parsed; NULL when it is not there (*missing 1) or is not valid JSON
 * (*missing 0). missing may be NULL. */
struct cJSON *mon_json_load_file(const char *path, int *missing);

/* The tree written to tmp_path, which then takes the place of path in one step (rename;
 * MoveFileEx on Windows, where rename does not replace a file). A failed write leaves path as
 * it was and removes tmp_path. Returns 1 when written. */
int mon_json_save_file(const char *path, const char *tmp_path, const struct cJSON *root);

/* The same for a file that holds passwords (USERS.JSON): the new file is readable and writable by
 * its owner only (mode 0600) from the moment it is made; a tmp_path left over is taken away first.
 * On Windows the file gets the folder's access list. */
int mon_json_save_private(const char *path, const char *tmp_path, const struct cJSON *root);

#ifdef __cplusplus
}
#endif

#endif /* NDMON_MON_XAT_H */
