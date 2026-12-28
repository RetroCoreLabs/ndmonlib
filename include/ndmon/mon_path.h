/*
 * SINTRAN III Path Translation Module
 *
 * Converts SINTRAN filenames to host filesystem paths.
 *
 * SINTRAN format: (USER)NAME:EXT
 * Host format:    {root}/USER/NAME.EXT
 *
 * Reference: SINTRAN III System Supervisor (ND-830003)
 */

#ifndef MON_PATH_H
#define MON_PATH_H

#include <stdbool.h>
#include <stdio.h>
#include <stddef.h>
#include <stdint.h>

/* Maximum lengths for SINTRAN name components */
#define SINTRAN_MAX_USER     16   /* Max user/directory name */
#define SINTRAN_MAX_NAME     16   /* Max filename */
#define SINTRAN_MAX_TYPE      4   /* Max file type/extension */
#define SINTRAN_MAX_PATH    256   /* Max full path */

/* SINTRAN string terminator */
#define SINTRAN_STRING_END  0x27  /* ASCII apostrophe */

/**
 * Parse SINTRAN filename into components.
 *
 * Input formats:
 *   "(USER)NAME:EXT"  -> user="USER", name="NAME", ext="EXT"
 *   "NAME:EXT"        -> user=NULL, name="NAME", ext="EXT"
 *   "NAME"            -> user=NULL, name="NAME", ext=NULL
 *
 * Handles 0x27 (apostrophe) as string terminator.
 *
 * Parameters:
 *   full_name - SINTRAN filename (may be 0x27 terminated)
 *   user      - Output buffer for user (can be NULL to skip)
 *   user_max  - Size of user buffer
 *   name      - Output buffer for filename
 *   name_max  - Size of name buffer
 *   ext       - Output buffer for extension (can be NULL to skip)
 *   ext_max   - Size of ext buffer
 *
 * Returns: 0 on success, -1 on error (invalid format, buffer too small)
 */
int mon_parse_sintran_name(const char* full_name,
                           char* user, size_t user_max,
                           char* name, size_t name_max,
                           char* ext, size_t ext_max);

/**
 * Translate SINTRAN path to host filesystem path.
 *
 * Input:  sintran_name="(SCRATCH)SCRATCH64", sintran_type="DATA"
 * Output: host_path="{sintran_root}/SCRATCH/SCRATCH64.DATA"
 *
 * If user not specified in sintran_name, uses current user from config.
 * If sintran_type is NULL or empty, no extension is added.
 *
 * Parameters:
 *   sintran_name - SINTRAN filename (may include (USER) prefix)
 *   sintran_type - SINTRAN file type/extension (can be NULL)
 *   host_path    - Output buffer for host path
 *   max_len      - Size of output buffer
 *
 * Returns: 0 on success, -1 on error (buffer too small, invalid input, or a name that leads out of
 * a user's folder: a '/' or '\' in the user, name or type, or a user that is empty or only dots
 * and spaces). No name reaches a file in the SINTRAN root itself, such as USERS.JSON. A caller
 * must not make a host path of its own when this fails.
 */
/* Why the last mon_translate_path or mon_translate_path_lookup of this thread gave no path, in words, with the
 * name: "" when it gave one. For the stop text of the call that asked (50B OpenFile). */
const char* mon_translate_path_why(void);
/* The directory answer of the last mon_translate_path on this thread that named "(DIR:USER)": 026 for a
 * directory not entered, 027 for a short name of more than one, 0 for none of those (the name had no
 * directory, it was found, or the refusal was for another reason). */
int mon_translate_path_directory_error(void);

int mon_translate_path(const char* sintran_name, const char* sintran_type,
                       char* host_path, size_t max_len);

/**
 * Resolve a SINTRAN name for LOOKUP (opening an existing file), applying the
 * verified GFILI fallback: search the caller's own directory first, and if the
 * file is not found there AND no (USER) was named, retry under user SYSTEM.
 * On success host_path is set to a path that exists (own or SYSTEM); if the file
 * is found in neither, host_path holds the own-directory path (so create/error
 * paths behave as before). Suppressed when a user is named or for SCRATCH- names.
 * Use mon_translate_path (not this) for creates - the fallback is lookup-only.
 *
 * Returns: 0 on success (path built), -1 on error (invalid input/buffer).
 */
int mon_translate_path_lookup(const char* sintran_name, const char* sintran_type,
                              char* host_path, size_t max_len);

/**
 * Ensure directory exists, creating if necessary.
 *
 * Creates parent directories as needed (like mkdir -p).
 *
 * Parameters:
 *   path - Directory path to create
 *
 * Returns: 0 on success, -1 on error
 */
int mon_ensure_directory(const char* path);

/** 1 when the host folder holds any entry (a file of the user, a side file), 0 when it is empty or
 * not there, -1 when it cannot be read. DELETE-USER: USER HAS FILES. */
int mon_directory_has_entries(const char* path);

/** Removes an empty host folder. 0 when removed or not there, -1 otherwise. */
int mon_remove_empty_directory(const char* path);

/**
 * Copy SINTRAN string, handling 0x27 terminator.
 *
 * Copies up to max_len-1 characters or until 0x27/0x00 is encountered.
 * Output is always null-terminated.
 *
 * Parameters:
 *   dst     - Destination buffer
 *   src     - Source SINTRAN string
 *   max_len - Size of destination buffer
 *
 * Returns: Number of characters copied (not including null terminator)
 */
size_t mon_strcpy_sintran(char* dst, const char* src, size_t max_len);

/**
 * Get length of SINTRAN string (up to 0x27 or 0x00 terminator).
 *
 * Parameters:
 *   str - SINTRAN string
 *
 * Returns: Length of string (not including terminator)
 */
size_t mon_strlen_sintran(const char* str);

/**
 * The name of the folder a host file lies in: the SINTRAN user of a host path
 * "<root>/<USER>/<NAME>.<TYPE>". 256B FullFileName and 327B FileSystemFunction 3 give it as
 * the user in "(PACK-ONE:USER)NAME:TYPE;1".
 *
 * The path translation writes '\' between the parts on Windows (mon_translate_path), so
 * there both '\' and '/' end a folder name; elsewhere only '/'.
 *
 * Parameters:
 *   host_path - the host path of the file
 *   owner     - receives the folder name, cut to size - 1 characters
 *   size      - size of owner
 *
 * Returns: length of the name written; 0, with owner "", when the path has no folder part.
 */
size_t mon_path_owner(const char* host_path, char* owner, size_t size);

/**
 * A SINTRAN file name checked part by part, for a call that looks up an existing file
 * (DELETE-FILE through 70B, 54B DeleteFile): (USER)NAME:TYPE;VERSION.
 *
 * What SINTRAN III answered, measured (nd-lang tests/moncall M70 cases 13 to 28, lane 2:
 * SINTRAN III VSX/500 L on nd100x, from an ND-500 and from an ND-100 program, the same on
 * both):
 *   - DELETE-FILE ../M70-K:DATA and DELETE-FILE M70\K:DATA printed ILLEGAL CHARACTER IN
 *     PARAMETER (021B). That '.', '/' and '\' each alone give 021B is an inference from
 *     those two cases.
 *   - Except: a name that starts with one or more name characters and then '.' is a remote
 *     file name, <channel name>.<local file name> (ND-60.134.2 page 31). Not measured, so
 *     stopped by name (MON_NAME_NOT_MEASURED; BUGS M264).
 *   - ;1 and ;2 after the type were read as versions (cases 25, 26).
 * Not measured, so refused with MON_NAME_NOT_MEASURED and a reason: any other character
 * than A-Z, a-z, 0-9 and '-' in a part (a '*' matches any character in SINTRAN's name
 * comparison), a part longer than SINTRAN_MAX_USER / _NAME / _TYPE, an empty part, a
 * directory part "(DIR:USER)", and a version that is not a decimal number from 1.
 * So no part of a name reaches a host path unchecked: '.', '/' and '\' never pass.
 */
typedef struct {
    char user[SINTRAN_MAX_USER + 1]; /* upper case; "" when the name has no (USER) part */
    char name[SINTRAN_MAX_NAME + 1]; /* upper case */
    char type[SINTRAN_MAX_TYPE + 1]; /* upper case; "" when not given */
    unsigned version;                /* 0 when not given */
    /* The directory of "(DIR:USER)NAME", upper case; "" when none. Only mon_check_sintran_name_dir
     * fills it: mon_check_sintran_name still refuses a directory part, so a caller that builds a
     * "(USER)NAME" from the parts never drops a directory it was given. */
    char dir[SINTRAN_MAX_USER + 1];
} SintranFileName;

#define MON_NAME_NOT_MEASURED (-1)

/* Returns 0; 17 (021B ILLEGAL CHARACTER IN PARAMETER); or MON_NAME_NOT_MEASURED with
 * why set. The name ends at the end of the C string or at an apostrophe. */
int mon_check_sintran_name(const char* spec, SintranFileName* out, char* why, size_t why_max);

/* The same, and a directory part "(DIR:USER)" is taken into out->dir (both parts checked as a user
 * name is; "(DIR:)" and a directory with no user stop by name). For a caller that looks the name up
 * in that directory (nd-lang docs/entered-directories-2026-12-18.md section 4.1). */
int mon_check_sintran_name_dir(const char* spec, SintranFileName* out, char* why, size_t why_max);

/** The directory and user of a name checked by mon_check_sintran_name_dir, found as SINTRAN III finds
 * them: the one name lookup every command uses (COPY-FILE, and every command that looks an existing
 * file up through the file table). Lane 2, SYSTEM, COPY-FILE (nd-lang
 * docs/measurements/short-names-lane2-2026-12-19.md): a directory is an entered one, whole or short
 * (PACK, P-O for PACK-ONE: mon_directory_find); a user is compared with COMPS (041552, mon_sintran_comps)
 * against the users of that directory: an exact name wins, a start of one user's name is that user (UT,
 * SY, RO, D-U for DOMAIN-USER), a start of two is 045B AMBIGUOUS USER NAME (S for SYSTEM and SCRATCH, R
 * for RONNY and RT), none is 046B NO SUCH USER NAME after a directory and 047B NO SUCH USER NAME IN MAIN
 * DIRECTORY without one (SYSTEM-X, U-T). The users of the main directory are the root's user list
 * (mon_user_match_shortened); those of an entered directory with a folder of its own are the folders
 * there. 0 with fn->user the whole user name and fn->dir the whole directory name, or "" for the main
 * directory (the one the file layer takes when none is named); 026B or 027B for the directory, 045B,
 * 046B or 047B for the user; -1 with why when the host cannot tell. A name with no user is left as it is
 * (the caller's default user). */
int mon_name_owner(SintranFileName* fn, char* why, size_t why_max);

/* fopen for a plain host file (or a directory, as fopen gives it): a FIFO, a socket or a device is not
 * opened, and the open never waits. NULL: not opened; mon_host_not_plain says whether that was why. */
FILE* mon_host_open(const char* path, const char* mode);

/* true when there is something at path that is neither a plain file nor a directory. */
bool mon_host_not_plain(const char* path);

#endif /* MON_PATH_H */
