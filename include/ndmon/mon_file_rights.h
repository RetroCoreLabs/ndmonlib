/*
 * mon_file_rights.h - SINTRAN III file access: the access word of each file, kept in the file's
 * side file NAME.TYPE.xat (mon_xat.h) under the key RetroIO uses, and the check SINTRAN III
 * makes on every open.
 *
 * The access word (NDInsight SINTRAN/Filesystem/on-disk-format/object-entry.md 4.2; RetroIO
 * FileRights.cs): own tier bits 0-4, friend tier 5-9, public tier 10-14, in each R=1 W=2 A=4
 * C=8 D=16. Bit 15 is RetroIO's own lock and no part of SINTRAN's word: it is never written and
 * is not looked at.
 *
 * Where each part lives (owner's decision 2026-12-01, nd-lang docs/file-rights-xat-analysis.md):
 *   - the word: side file key "rights" (RetroIO FileRights.PropertyKey), a JSON number. A file
 *     with no "rights" but with "ndfs.access_bits" (a file copied off a pack by RetroCommander)
 *     has that word, the order RetroIO reads them in;
 *   - the creator: side file key "rights.owner" (RetroIO FileRights.OwnerPropertyKey), the user
 *     name, written when ndmonlib makes a file. The owner SINTRAN checks against is the user
 *     folder the file lies in (mon_path_owner), as the object entry lies in that user's chain;
 *   - a file with no word: the default file access of the folder's user (USERS.JSON
 *     "ndfs.default_file_access", mon_config.h), else MON_RIGHTS_SYSTEM_DEFAULT;
 *   - friends: USERS.JSON "ndfs.friends" of the owner, "NAME=LETTERS,...".
 */
#ifndef NDMON_MON_FILE_RIGHTS_H
#define NDMON_MON_FILE_RIGHTS_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MON_RIGHT_R 0x01u
#define MON_RIGHT_W 0x02u
#define MON_RIGHT_A 0x04u
#define MON_RIGHT_C 0x08u
#define MON_RIGHT_D 0x10u

/* Side file keys, the same as RetroIO's. */
#define MON_XAT_RIGHTS_KEY       "rights"
#define MON_XAT_RIGHTS_OWNER_KEY "rights.owner"
#define MON_XAT_NDFS_ACCESS_KEY  "ndfs.access_bits"

/* Public R, friend RWA, own RWACD: the default "when the system is generated" (ND-60.128.5
 * @SET-DEFAULT-FILE-ACCESS, page 256). Measured: user LANE2 made with ndtool --useradd had this
 * default, and CREATE-FILE (221B), a quoted name to 50B and the NC compiler's new files all got
 * it (nd-lang probes G50R, lane 2: SINTRAN III VSX/500 L on nd100x with its ND-5000). */
#define MON_RIGHTS_SYSTEM_DEFAULT 0x04FFu

/* The three tiers in one word. */
#define MON_RIGHTS_WORD(pub, fr, own) \
    ((((unsigned)(pub) & 0x1Fu) << 10) | (((unsigned)(fr) & 0x1Fu) << 5) | ((unsigned)(own) & 0x1Fu))

/* Letters of one tier, as 237B SetFileAccess takes them, into bits. 0 and the bits; 17 (021B
 * ILLEGAL CHARACTER IN PARAMETER) for a letter SINTRAN does not take; MON_RIGHTS_UNCHANGED for
 * an empty text, which leaves the tier as it was (see mon_file_rights.c). */
#define MON_RIGHTS_NOT_MEASURED (-1)
#define MON_RIGHTS_UNCHANGED    (-2)
int mon_rights_letters(const char *text, unsigned *bits);

/* The access word of a host file and the user it belongs to (its folder). 0, or -1 with why set
 * (a side file that cannot be read, a key of the wrong form, a bad default in USERS.JSON). */
int mon_rights_of_file(const char *host_path, unsigned *word, char *owner, size_t owner_max,
                       char *why, size_t why_max);

/* The tier of the file's word that applies to user: own when user owns it, else the friend tier
 * masked by user's friend letters on the owner's list, else public. 0, or -1 with why set. */
int mon_rights_for_user(const char *host_path, const char *user, unsigned *tier, char *why,
                        size_t why_max);

/* Writes word as the file's "rights" (bit 15 left out). 0, or -1 with why set. */
int mon_rights_set(const char *host_path, unsigned word, char *why, size_t why_max);

/* A file the user just made: "rights" = the user's default file access, "rights.owner" = the
 * user, as SINTRAN copies the default into the new object entry at create time (ND-60.128.5
 * page 256). 0, or -1 with why set. */
int mon_rights_new_file(const char *host_path, const char *user, char *why, size_t why_max);

/* The SINTRAN error an open with access_code gets from the tier (50B; 0 = allowed), from the
 * lane-2 table in mon_file_rights.c; MON_RIGHTS_NOT_MEASURED for a code and tier whose answer
 * was not measured. contiguous: 1 a contiguous file, 0 an indexed file, -1 not known (codes 6,
 * 7 and 8 depend on it; the others do not look at it). */
int mon_rights_open_error(unsigned access_code, unsigned tier, int contiguous);

#ifdef __cplusplus
}
#endif

#endif /* NDMON_MON_FILE_RIGHTS_H */
