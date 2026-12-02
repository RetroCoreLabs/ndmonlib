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
 * JSON numbers. Written when ndmonlib makes a file and kept by every open of a file that has them
 * (mon_file_table.c); a file without them (put into the host folder by hand) does not get them. */
#define MON_XAT_DATE_CREATED_KEY   "ndfs.date_created"
#define MON_XAT_LAST_READ_KEY      "ndfs.last_read_date"
#define MON_XAT_LAST_WRITE_KEY     "ndfs.last_write_date"
#define MON_XAT_OPEN_COUNT_KEY     "ndfs.total_open_count"
/* RetroIO NdfsPropertyBagKeys.FileTypeFlags: object entry bytes 28-29 (FILETYPE_ bits). Read
 * only; ndmonlib does not write it. */
#define MON_XAT_FILE_TYPE_FLAGS_KEY "ndfs.file_type_flags"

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

#ifdef __cplusplus
}
#endif

#endif /* NDMON_MON_XAT_H */
