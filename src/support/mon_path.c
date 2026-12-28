/*
 * SINTRAN III Path Translation Module
 *
 * Converts SINTRAN filenames to host filesystem paths.
 *
 * Reference: SINTRAN III System Supervisor (ND-830003)
 */

#include "mon_path.h"
#include "mon_config.h"
#include "mon_log.h"
#include "mon_host_files.h"
#include "mon_file_table.h"

#include <string.h>
#include <stdio.h>
#include <ctype.h>
#include <sys/stat.h>
#include <dirent.h>
#include <errno.h>

#ifdef _WIN32
#include <direct.h>
#include <io.h>
#include <windows.h>
#define mkdir(path, mode) _mkdir(path)
#define PATH_SEP '\\'
#else
#include <unistd.h>
#include <fcntl.h>
#define PATH_SEP '/'
#endif

/* ============================================================
 * String Helpers
 * ============================================================ */

size_t mon_strlen_sintran(const char* str) {
    if (!str) return 0;

    size_t len = 0;
    while (str[len] != '\0' && (uint8_t)str[len] != SINTRAN_STRING_END) {
        len++;
    }
    return len;
}

size_t mon_strcpy_sintran(char* dst, const char* src, size_t max_len) {
    if (!dst || max_len == 0) return 0;
    if (!src) {
        dst[0] = '\0';
        return 0;
    }

    size_t i = 0;
    while (i < max_len - 1 && src[i] != '\0' && (uint8_t)src[i] != SINTRAN_STRING_END) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
    return i;
}

/* Convert character to uppercase */
static char to_upper(char c) {
    if (c >= 'a' && c <= 'z') {
        return c - 'a' + 'A';
    }
    return c;
}

/* Copy string converting to uppercase */
static size_t strcpy_upper(char* dst, const char* src, size_t max_len) {
    if (!dst || max_len == 0) return 0;
    if (!src) {
        dst[0] = '\0';
        return 0;
    }

    size_t i = 0;
    while (i < max_len - 1 && src[i] != '\0') {
        dst[i] = to_upper(src[i]);
        i++;
    }
    dst[i] = '\0';
    return i;
}

/* ============================================================
 * Path Parsing
 * ============================================================ */

int mon_parse_sintran_name(const char* full_name,
                           char* user, size_t user_max,
                           char* name, size_t name_max,
                           char* ext, size_t ext_max) {
    if (!full_name || !name || name_max == 0) {
        return -1;
    }

    /* Initialize outputs */
    if (user && user_max > 0) user[0] = '\0';
    name[0] = '\0';
    if (ext && ext_max > 0) ext[0] = '\0';

    /* Get effective length (handle 0x27 terminator) */
    size_t len = mon_strlen_sintran(full_name);
    if (len == 0) {
        return -1;  /* Empty filename */
    }

    const char* p = full_name;
    const char* end = full_name + len;

    /* Check for (USER) prefix */
    if (*p == '(') {
        p++;
        const char* user_start = p;

        /* Find closing parenthesis */
        while (p < end && *p != ')') {
            p++;
        }

        if (p >= end) {
            return -1;  /* Missing closing parenthesis */
        }

        /* Extract user. SINTRAN allows a directory-qualified form
         * "(DIR:USER)" (e.g. "(PACK-ONE:P-HANSEN)", see MON 214B parameter
         * docs); our host mapping has no directory level, so keep only the
         * USER part after the last ':' inside the parentheses. */
        if (user && user_max > 0) {
            const char* u = user_start;
            for (const char* q = user_start; q < p; q++) {
                if (*q == ':') u = q + 1;
            }
            size_t user_len = p - u;
            if (user_len >= user_max) user_len = user_max - 1;
            for (size_t i = 0; i < user_len; i++) {
                user[i] = to_upper(u[i]);
            }
            user[user_len] = '\0';
        }

        p++;  /* Skip ')' */
    }

    /* Find filename (up to ':', ';' or end). A trailing ";VERSION" (as in the
     * canonical DEABF form "(DIR:USER)NAME:TYPE;VERSION") is not part of the
     * name or type - our host files carry a single version, so it is parsed
     * off and ignored. */
    const char* name_start = p;
    while (p < end && *p != ':' && *p != ';') {
        p++;
    }

    /* Extract name */
    size_t name_len = p - name_start;
    if (name_len == 0) {
        return -1;  /* Empty filename */
    }
    if (name_len >= name_max) name_len = name_max - 1;
    for (size_t i = 0; i < name_len; i++) {
        name[i] = to_upper(name_start[i]);
    }
    name[name_len] = '\0';

    /* Check for :EXT (stops at ';VERSION' if present) */
    if (p < end && *p == ':') {
        p++;  /* Skip ':' */
        if (ext && ext_max > 0 && p < end) {
            const char* ext_end = p;
            while (ext_end < end && *ext_end != ';') {
                ext_end++;
            }
            size_t ext_len = ext_end - p;
            if (ext_len >= ext_max) ext_len = ext_max - 1;
            for (size_t i = 0; i < ext_len; i++) {
                ext[i] = to_upper(p[i]);
            }
            ext[ext_len] = '\0';
        }
    }

    return 0;
}

/* ============================================================
 * Path Translation
 * ============================================================ */

/* 1 when user, name or ext holds a separator of any host ('\\' is one on Windows), or the user is
 * empty or only dots and spaces ("." and "..", and what Windows takes as them). */
static int leaves_folder(const char* user, const char* name, const char* ext) {
    if (strpbrk(user, "/\\") || strpbrk(name, "/\\") || strpbrk(ext, "/\\")) return 1;
    return user[strspn(user, ". ")] == '\0';
}

/* The directory part of "(DIR:USER)NAME:TYPE", upper case: the text between '(' and the last ':' inside the
 * brackets (mon_parse_sintran_name takes the user after that ':'). Empty when the name has no brackets, no ':'
 * in them, or nothing before the ':' ("(:USER)", which SINTRAN takes as the default directory). */
static void directory_part(const char* full_name, char* dir, size_t size) {
    const size_t len = mon_strlen_sintran(full_name);
    size_t colon = 0, n = 0;
    dir[0] = '\0';
    if (len == 0 || full_name[0] != '(') return;
    for (size_t i = 1; i < len && full_name[i] != ')'; i++) {
        if (full_name[i] == ':') colon = i;
    }
    if (colon <= 1) return;
    for (size_t i = 1; i < colon && n + 1 < size; i++) dir[n++] = to_upper(full_name[i]);
    dir[n] = '\0';
}

/* mon_translate_path_why: the reason of this thread's last refusal. */
static _Thread_local char s_path_why[400];
static _Thread_local int s_path_dir_error;   /* mon_translate_path_directory_error */
int mon_translate_path_directory_error(void) {
    return s_path_dir_error;
}

const char* mon_translate_path_why(void) {
    return s_path_why;
}

/* The name as text for a reason: the SINTRAN string up to its end mark, at most 80 characters. */
static void name_text(const char* sintran_name, char* out, size_t size) {
    size_t n = sintran_name ? mon_strlen_sintran(sintran_name) : 0;
    if (n >= size) n = size - 1;
    if (n > 80) n = 80;
    for (size_t i = 0; i < n; i++) out[i] = sintran_name[i];
    out[n] = '\0';
}

/* A remote file name: <channel name>.<local file name> (ND-60.134.2 SINTRAN III Communication Guide page 31:
 * "the syntax of a remote file name is: <channel name>.<local file name>", for example KANAL4.(SYS)FTNLIBR:BRF and
 * CH-2."FILE-2"). Here: one or more name characters (A-Z, a-z, 0-9, '-') at the start, then '.', then anything.
 * What SINTRAN III does with one (with a channel of that name, and without) is not measured, so every name check
 * stops it by name with the same text (BUGS M264; remote access is parked until the network phase is decided). A
 * name that starts with '.' is no channel name: "../X:DATA" keeps 021B (M70 case 27). */
static const char REMOTE_NAME_WHY[] =
    "a remote file name (<channel>.<file>): not measured, remote file access is not built";

static bool is_remote_name(const char* spec, size_t len) {
    size_t i = 0;
    while (i < len && ((spec[i] >= 'A' && spec[i] <= 'Z') || (spec[i] >= 'a' && spec[i] <= 'z') ||
                       (spec[i] >= '0' && spec[i] <= '9') || spec[i] == '-'))
        i++;
    return i > 0 && i + 1 < len && spec[i] == '.';
}

int mon_translate_path(const char* sintran_name, const char* sintran_type,
                       char* host_path, size_t max_len) {
    char shown[96];
    s_path_why[0] = '\0';
    s_path_dir_error = 0;
    if (!sintran_name || !host_path || max_len == 0) {
        snprintf(s_path_why, sizeof s_path_why, "no name or no room for the host path");
        return -1;
    }
    name_text(sintran_name, shown, sizeof shown);
    if (is_remote_name(sintran_name, mon_strlen_sintran(sintran_name))) {
        snprintf(s_path_why, sizeof s_path_why, "%s", REMOTE_NAME_WHY);
        return -1;
    }

    char user[SINTRAN_MAX_USER + 1] = {0};
    char name[SINTRAN_MAX_NAME + 1] = {0};
    char ext[SINTRAN_MAX_TYPE + 1] = {0};

    /* Parse the SINTRAN name */
    if (mon_parse_sintran_name(sintran_name, user, sizeof(user),
                               name, sizeof(name), ext, sizeof(ext)) != 0) {
        /* Fallback: use filename directly */
        mon_strcpy_sintran(name, sintran_name, sizeof(name));
    }

    /* Use sintran_type if extension not in name */
    if (ext[0] == '\0' && sintran_type && sintran_type[0] != '\0' &&
        (uint8_t)sintran_type[0] != SINTRAN_STRING_END) {
        mon_strcpy_sintran(ext, sintran_type, sizeof(ext));
        /* Convert to uppercase */
        for (size_t i = 0; ext[i]; i++) {
            ext[i] = to_upper(ext[i]);
        }
    }

    /* A name that starts SCRATCH- with no user given is the current user's, like any other name. Measured on lane 2
     * (boot 714, row MLB-SCRN, BUGS M257): SYSTEM's CREATE-FILE SCRATCH-TEST:DATA made (PACK-ONE:SYSTEM)SCRATCH-TEST,
     * (SCRATCH)SCRATCH-TEST listed nothing, and the pack's SCRATCH-SEG-01 files are SYSTEM's. Until then such a name
     * was sent to user SCRATCH here (from the first commit, not measured). */

    /* Use current user if not specified */
    if (user[0] == '\0') {
        const char* current_user = mon_config_get_current_user();
        if (current_user) {
            strcpy_upper(user, current_user, sizeof(user));
        }
    }

    /* The file lies in one user's folder under the root, whatever the name holds: never in the
     * root itself (USERS.JSON, which holds passwords) and never outside it. */
    if (leaves_folder(user, name, ext)) {
        mon_log(MON_LOG_WARN, "Path translation: '%s' + '%s' leads out of a user's folder: refused",
                sintran_name, sintran_type ? sintran_type : "");
        snprintf(s_path_why, sizeof s_path_why, "the name '%s' has a / or \\, or a user of dots only, so its host "
                 "path would leave the user's folder", shown);
        return -1;
    }

    /* Build host path */
    const char* root = mon_config_get_sintran_root();
    if (!root || root[0] == '\0') {
        root = ".";
    }

    /* "(DIR:USER)": the directory is looked up in the entered list, whole or short (GDIRI,
     * mon_directory_find), and its users are in the folder the host gives it; an empty folder is the
     * root (the main directory). A directory not entered (026B), a short name for two (027B) or a host
     * with no list gives no path. nd-lang docs/entered-directories-2026-12-18.md section 5 step 1. */
    char dir[64];
    MonDirectoryInfo entered;
    directory_part(sintran_name, dir, sizeof dir);
    if (dir[0] != '\0') {
        const int found = mon_directory_find(dir, &entered);
        if (found != 0) {
            s_path_dir_error = (found == 026 || found == 027) ? found : 0;
            mon_log(MON_LOG_DEBUG, "Path translation: '%s': directory %s not found (%o)", sintran_name, dir,
                    (unsigned)(found < 0 ? 0 : found));
            snprintf(s_path_why, sizeof s_path_why, "the name '%s' names directory %s, which %s", shown, dir,
                     found == 026 ? "is not entered (026B)"
                     : found == 027 ? "is a short name for more than one entered directory (027B)"
                                    : "the host's directory list cannot be read for");
            return -1;
        }
        if (entered.host_root[0] != '\0') root = entered.host_root;
    }

    int written;
    if (user[0] && ext[0]) {
        written = snprintf(host_path, max_len, "%s%c%s%c%s.%s",
                          root, PATH_SEP, user, PATH_SEP, name, ext);
    } else if (user[0]) {
        written = snprintf(host_path, max_len, "%s%c%s%c%s",
                          root, PATH_SEP, user, PATH_SEP, name);
    } else if (ext[0]) {
        written = snprintf(host_path, max_len, "%s%c%s.%s",
                          root, PATH_SEP, name, ext);
    } else {
        written = snprintf(host_path, max_len, "%s%c%s",
                          root, PATH_SEP, name);
    }

    if (written < 0 || (size_t)written >= max_len) {
        snprintf(s_path_why, sizeof s_path_why, "the host path of '%s' is longer than %u characters", shown,
                 (unsigned)max_len - 1u);
        return -1;  /* Buffer too small */
    }

    mon_log(MON_LOG_DEBUG, "Path translation: '%s' + '%s' -> '%s'",
            sintran_name, sintran_type ? sintran_type : "", host_path);

    /* No folder is made here: making the path is a look-up (BUGS.md M206). Up to 2026-12-24 the user's folder was
     * made on every call, so looking up "(211093:F)IN-" made a folder F on the floppy, which then fitted the short
     * user F exactly. A folder is made when a file is made in it (mon_hf_open with w or a, mon_hf_rename). */
    return 0;
}

int mon_translate_path_lookup(const char* sintran_name, const char* sintran_type,
                              char* host_path, size_t max_len) {
    /* Primary resolution: the caller's own (or an explicitly named) directory. */
    if (mon_translate_path(sintran_name, sintran_type, host_path, max_len) != 0) {
        return -1;
    }
    if (mon_hf_exists(host_path)) {
        return 0;  /* found in own/named directory - no fallback needed */
    }

    /* SINTRAN GFILI "unqualified open" fallback, byte-verified against carve
     * 006-S3FS (GFILI @057173B -> GOBJI @056326B twice: own scan, then a SYSTEM
     * scan via GSYSI @055540B; ND-60.050.06 Users Guide L1720-1724). Rule: a name
     * NOT found in the caller's own directory is retried under user SYSTEM - BUT
     * only when NO user was named. GFILI zeroes its ,B40 gate when the spec's
     * first char is '(' (a (USER) prefix) and then skips the fallback. The
     * friend/access check (GFIAC) is a SEPARATE post-resolution stage, not part
     * of this lookup, so it is not modelled here. SYSTEM is modelled as a fixed
     * directory (the real resolver names it via GSYSI->GMUSI). */
    char user[SINTRAN_MAX_USER + 1] = {0};
    char name[SINTRAN_MAX_NAME + 1] = {0};
    char ext[SINTRAN_MAX_TYPE + 1] = {0};
    if (mon_parse_sintran_name(sintran_name, user, sizeof(user),
                               name, sizeof(name), ext, sizeof(ext)) != 0) {
        mon_strcpy_sintran(name, sintran_name, sizeof(name));
    }
    if (user[0] != '\0') {
        return 0;  /* a user was named -> only that directory is searched */
    }
    if (strncmp(name, "SCRATCH-", 8) == 0) {
        return 0;  /* scratch-routed name -> not a SYSTEM candidate */
    }

    /* GOBJI's own scan takes an abbreviation as well as the whole name, and SYSTEM is only looked at when the own
     * scan found nothing. So an own file the name abbreviates wins over the whole name in SYSTEM: DUMPFL as
     * BPUN-FILES opened its own MEMTOF-2326A for MEMTOF, not (SYSTEM)MEMTOF (lane 2, instruction lane 2026-12-25).
     * The own path is kept; the open resolves the abbreviation from it. More than one own fit (-47) goes on to
     * SYSTEM: GFILI takes an exact SYSTEM name then, but not a SYSTEM abbreviation (057405-057455, NDInsight
     * file-system-s3fs/routines/057173-GFILI/SEARCH-ORDER.md step 4). With no exact SYSTEM file the own path is
     * kept below, and the open answers 057B. */
    {
        char own_fit[SINTRAN_MAX_PATH];
        if (mon_resolve_abbrev(host_path, own_fit, sizeof own_fit) == 0) {
            return 0;
        }
    }

    /* Retry under (SYSTEM). Reuse the primary translator with an explicit prefix. */
    char system_spec[SINTRAN_MAX_PATH];
    if (snprintf(system_spec, sizeof(system_spec), "(SYSTEM)%s", name)
        >= (int)sizeof(system_spec)) {
        return 0;  /* too long - keep the own-dir path for error reporting */
    }
    const char* type_for_sys = ext[0] ? ext : sintran_type;
    char sys_path[SINTRAN_MAX_PATH];
    if (mon_translate_path(system_spec, type_for_sys, sys_path, sizeof(sys_path)) == 0
        && mon_hf_exists(sys_path)) {
        mon_strcpy_sintran(host_path, sys_path, max_len);
        mon_log(MON_LOG_DEBUG,
                "SINTRAN SYSTEM fallback: '%s' not in own dir -> '%s'",
                sintran_name, host_path);
        return 0;
    }

    /* Not found anywhere: keep the own-directory path (for create/error paths). */
    return 0;
}

/* ============================================================
 * Directory Creation
 * ============================================================ */

int mon_ensure_directory(const char* path) {
    if (!path || path[0] == '\0') {
        return -1;
    }

    /* Make a mutable copy */
    char tmp[SINTRAN_MAX_PATH];
    size_t len = strlen(path);
    if (len >= sizeof(tmp)) {
        return -1;
    }
    strcpy(tmp, path);

    /* Remove trailing separator if present */
    if (len > 0 && (tmp[len - 1] == '/' || tmp[len - 1] == '\\')) {
        tmp[len - 1] = '\0';
        len--;
    }

    /* Create each directory component. The first character is skipped: a leading / is the root,
     * not a folder to make. On Windows a drive (C:/ or C:\) is skipped too: _mkdir("C:") and
     * stat("C:") both fail there, so a walk that asked for it could make no folder at all. */
    char* start = tmp + 1;
#ifdef _WIN32
    if (isalpha((unsigned char)tmp[0]) && tmp[1] == ':' && (tmp[2] == '/' || tmp[2] == '\\')) {
        start = tmp + 3;
    }
#endif
    for (char* p = start; *p; p++) {
        if (*p == '/' || *p == '\\') {
            *p = '\0';

            /* Made by the host, or already a folder (mon_host_files.h) */
            if (mon_hf_make_dir(tmp) != 0) {
                mon_log(MON_LOG_ERROR, "Failed to create directory '%s'", tmp);
                return -1;
            }

            *p = PATH_SEP;
        }
    }

    /* Create final directory */
    if (mon_hf_make_dir(tmp) != 0) {
        mon_log(MON_LOG_ERROR, "Failed to create directory '%s'", tmp);
        return -1;
    }

    return 0;
}

/* ============================================================
 * The folder (SINTRAN user) of a host path
 * ============================================================ */

/* '\' is a separator on Windows only: mon_translate_path writes PATH_SEP there, and a root
 * given with '/' (as CMake writes paths) keeps its '/' too. */
static int is_host_separator(char c) {
#ifdef _WIN32
    return c == '/' || c == '\\';
#else
    return c == '/';
#endif
}

/* ============================================================
 * Name check for lookups of existing files (see mon_path.h)
 * ============================================================ */

static int name_char(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
           c == '-';
}

static int stop(char* why, size_t why_max, const char* text) {
    if (why && why_max) snprintf(why, why_max, "%s", text);
    return MON_NAME_NOT_MEASURED;
}

/* One part, up to a character in `ends` or the end: checked and copied upper case.
 * Returns 0, 17 (021B) or MON_NAME_NOT_MEASURED. */
static int name_part(const char** pp, const char* end, const char* ends, char* out,
                     size_t max, const char* what, char* why, size_t why_max) {
    const char* p = *pp;
    size_t n = 0;
    char text[96];
    while (p < end && !strchr(ends, *p)) {
        char c = *p;
        if (c == '.' || c == '/' || c == '\\') return 17; /* M70 cases 27, 28 */
        /* '#' in a name: 021B from 54B (nd-lang probe MOND5 j, D5#4:DATA, as SYSTEM and LANE2;
         * docs/measurements/moncall-54b-nd100-2026-12-09.md) */
        if (c == '#') return 17;
        /* byte 250B first, then 002B: 021B from 54B, 14 times, P+1 (lane 2 boot 705, row MLB-FE54D: PFTNH2 linked
         * with FORT48-2BANK-E0, as SYSTEM, X 005055B; MON trace and a debugger read at the MON 54). Whether SINTRAN
         * strips bit 7 first (250B would then be '(') was not read, so only this byte is taken. NOT
         * VALIDATED: that the debugger's D-space read at X is the page table SINTRAN reads the name through. */
        if ((unsigned char)c == 0250u) return 17;
        if (!name_char(c)) {
            snprintf(text, sizeof text, "the character '%c' in a %s (not measured)", c, what);
            return stop(why, why_max, text);
        }
        if (n >= max) {
            snprintf(text, sizeof text, "a %s longer than %zu characters (not measured)", what, max);
            return stop(why, why_max, text);
        }
        out[n++] = to_upper(c);
        p++;
    }
    out[n] = '\0';
    if (n == 0) {
        snprintf(text, sizeof text, "an empty %s (not measured)", what);
        return stop(why, why_max, text);
    }
    *pp = p;
    return 0;
}

static int check_name(const char* spec, SintranFileName* out, bool take_dir, char* why, size_t why_max);

int mon_check_sintran_name(const char* spec, SintranFileName* out, char* why, size_t why_max) {
    return check_name(spec, out, false, why, why_max);
}

int mon_check_sintran_name_dir(const char* spec, SintranFileName* out, char* why, size_t why_max) {
    return check_name(spec, out, true, why, why_max);
}

static int check_name(const char* spec, SintranFileName* out, bool take_dir, char* why, size_t why_max) {
    const char* p;
    const char* end;
    int r;

    if (!spec || !out) return stop(why, why_max, "no file name");
    memset(out, 0, sizeof *out);
    p = spec;
    end = spec + mon_strlen_sintran(spec);
    if (p == end) return stop(why, why_max, "an empty file name (not measured)");
    if (is_remote_name(p, (size_t)(end - p))) return stop(why, why_max, REMOTE_NAME_WHY);

    /* "()NAME" (no ':') takes the same SEPOB path: both parts empty (lane 2, wp1w as SYSTEM, MON lane low boot 16,
     * 2026-12-25: DELETE-FILE ()ZQD54:DATA deleted the own file; probe M54E's 54B on ()ZQE54:DATA took the skip and
     * on ()X-COM-37:SAVE gave 056B; L07 SEPOB 056750B-056765B read in the bytes). Only SYSTEM was measured with
     * "()"; that another user gets the same as with "(:)" rests on that one code path. */
    const size_t own_len = (*p == '(' && end - p >= 2 && p[1] == ')') ? 2u
                           : (*p == '(' && end - p >= 3 && p[1] == ':' && p[2] == ')') ? 3u : 0u;
    if (own_len != 0u)
    {
        /* "(:)NAME": the logged-in user's own directory. L07 carve (NOTIS lane 2026-12-23, NDInsight
         * re/file-system-s3fs/routines/056645-SEPOB): SEPPA splits "(X)Y", SEPST splits X at ':', and with both
         * parts empty SEPOB 056753B-056763B takes CUSER (146274B) as the user and USDI (146275B) as the
         * directory. Measured on lane 2 (lane B, logged in as LANE2, WSL ~/laneB-keep/qdcol-t and qdcol-p,
         * probe DCOL): DELETE-FILE (:)DFA:DATA deleted LANE2's file and left SYSTEM's; with the file only in
         * SYSTEM it gave NO SUCH FILE NAME, so SYSTEM is not searched. The user is filled in here, so the name
         * counts as one with a user and no SYSTEM retry follows. Whether CUSER is the user after a 241B switch
         * is NOT VALIDATED: only the log-in user was measured. */
        const char *cur = mon_config_get_current_user();
        if (cur == NULL || cur[0] == '\0')
            return stop(why, why_max, "(:) with no logged-in user (not measured)");
        if (strlen(cur) > SINTRAN_MAX_USER)
            return stop(why, why_max, "(:) with a user name too long");
        for (size_t i = 0; cur[i] != '\0'; i++)
            out->user[i] = to_upper(cur[i]);
        p += own_len;
    }
    else if (*p == '(')
    {
        p++;
        /* "(:USER)": the default directory, as "(USER)" (COPY-FILE ... (:SYSTEM)... and (:SY)HELLO:C
         * printed nothing on lane 2: nd-lang docs/measurements/round19-lane2-2026-12-13.md section 3,
         * docs/measurements/short-names-lane2-2026-12-19.md) */
        if (take_dir && p < end && *p == ':') p++;
        r = name_part(&p, end, "):", out->user, SINTRAN_MAX_USER, "user name", why, why_max);
        if (r) return r;
        if (p < end && *p == ':') {
            if (!take_dir) return stop(why, why_max, "a directory part (DIR:USER) (not measured)");
            /* "(DIR:USER)": what was read is the directory; the user follows */
            snprintf(out->dir, sizeof out->dir, "%s", out->user);
            out->user[0] = '\0';
            p++;
            r = name_part(&p, end, ")", out->user, SINTRAN_MAX_USER, "user name", why, why_max);
            if (r) return r;
        }
        if (p >= end) return stop(why, why_max, "a user part without ')' (not measured)");
        p++; /* ')' */
    }
    r = name_part(&p, end, ":;", out->name, SINTRAN_MAX_NAME, "file name", why, why_max);
    if (r) return r;
    if (p < end && *p == ':') {
        p++;
        r = name_part(&p, end, ";", out->type, SINTRAN_MAX_TYPE, "file type", why, why_max);
        if (r) return r;
    }
    if (p < end && *p == ';') {
        unsigned v = 0;
        p++;
        if (p == end) return stop(why, why_max, "an empty version (not measured)");
        while (p < end) {
            if (*p < '0' || *p > '9' || v > 9999u)
                return stop(why, why_max, "a version that is not a decimal number (not measured)");
            v = v * 10u + (unsigned)(*p - '0');
            p++;
        }
        if (v == 0) return stop(why, why_max, "version 0 (not measured)");
        out->version = v;
    }
    return 0;
}

/* One user of an entered directory with a folder of its own: its users are the folders there (the
 * layout mon_translate_path builds, "<host_root>/<USER>/<NAME>.<TYPE>"). COMPS as for the main
 * directory's users (mon_user_match_shortened): an exact name wins, one shortening is that user,
 * two are 045B. 0 and the folder name; 045B; 046B for none; -1 with why when the folder cannot be
 * read. */
static int folder_user(const char* host_root, const char* want, char* user, size_t size, char* why,
                       size_t why_max) {
    MonHostName* names = NULL;
    size_t count = 0, i;
    unsigned fits = 0;
    char fit[sizeof(MonHostName)] = "";
    if (mon_hf_names(host_root, &names, &count) < 0) {
        snprintf(why, why_max, "the folder of an entered directory cannot be read");
        return -1;
    }
    for (i = 0; i < count; i++) {
        char at[sizeof(MonHostName) + 1u];
        MonHostStat st;
        int r;
        if (names[i][0] == '.') continue;
        snprintf(at, sizeof at, "%s%c%s", host_root, PATH_SEP, names[i]);
        if (mon_hf_stat(at, &st) != 0 || !st.is_dir) continue;
        r = mon_sintran_comps(want, names[i]);
        if (r == 0) continue;
        snprintf(fit, sizeof fit, "%s", names[i]);
        if (r == 2) {
            fits = 1;
            break;
        }
        fits++;
    }
    mon_hf_names_free(names);
    if (fits > 1u) return 045;
    if (fits == 0u) return 046;
    if (strlen(fit) >= size) {
        snprintf(why, why_max, "a user folder name this long");
        return -1;
    }
    snprintf(user, size, "%s", fit);
    return 0;
}

int mon_name_owner(SintranFileName* fn, char* why, size_t why_max) {
    MonDirectoryInfo d;
    char user[sizeof fn->user];
    const int dir_named = fn->dir[0] != '\0';
    int r;
    memset(&d, 0, sizeof d);
    if (dir_named) {
        r = mon_directory_find(fn->dir, &d);
        if (r == 026 || r == 027) return r;
        if (r != 0) {
            snprintf(why, why_max, "the host's list of entered directories cannot be read");
            return -1;
        }
    }
    if (fn->user[0] != '\0') {
        if (dir_named && d.host_root[0] != '\0') {
            r = folder_user(d.host_root, fn->user, user, sizeof user, why, why_max);
        } else {
            char uwhy[200];
            r = mon_user_match_shortened(fn->user, strlen(fn->user), user, sizeof user, uwhy, sizeof uwhy);
            /* No such user: 046B NO SUCH USER NAME after a directory ((PACK-ONE:NOSUCH)), 047B NO SUCH
             * USER NAME IN MAIN DIRECTORY without one ((SYSTEM-X), (U-T)) */
            if (r == 047 && dir_named) r = 046;
            if (r < 0) snprintf(why, why_max, "%s", uwhy);
        }
        if (r != 0) return r;
        snprintf(fn->user, sizeof fn->user, "%s", user);
    }
    /* The main directory is the one the file layer takes when no directory is named */
    if (dir_named) {
        if (d.host_root[0] == '\0') fn->dir[0] = '\0';
        else {
            const size_t n = strlen(d.name);
            if (n >= sizeof fn->dir) {
                snprintf(why, why_max, "an entered directory name longer than %u characters",
                         (unsigned)sizeof fn->dir - 1u);
                return -1;
            }
            memcpy(fn->dir, d.name, n + 1u);
        }
    }
    return 0;
}

size_t mon_path_owner(const char* host_path, char* owner, size_t size) {
    if (!owner || size == 0) return 0;
    owner[0] = '\0';
    if (!host_path) return 0;
    const char* last = NULL;
    for (const char* p = host_path; *p != '\0'; p++) {
        if (is_host_separator(*p)) last = p;
    }
    if (!last || last == host_path) return 0;
    const char* prev = last - 1;
    while (prev > host_path && !is_host_separator(*prev)) prev--;
    if (is_host_separator(*prev)) prev++;
    size_t n = (size_t)(last - prev);
    if (n >= size) n = size - 1;
    memcpy(owner, prev, n);
    owner[n] = '\0';
    return n;
}

bool mon_host_not_plain(const char* path) {
    MonHostStat st;
    if (mon_hf_stat(path, &st) != 0 || !st.exists) return false;
    return !st.is_plain && !st.is_dir;
}

FILE* mon_host_open(const char* path, const char* mode) {
    if (mon_host_not_plain(path)) return NULL;   /* a device is not even opened */
#ifdef _WIN32
    FILE* f = fopen(path, mode);
    if (f && GetFileType((HANDLE)_get_osfhandle(_fileno(f))) != FILE_TYPE_DISK) {
        fclose(f);
        return NULL;
    }
    return f;
#else
    /* O_NONBLOCK and the fstat after the open: the name may be another thing by now. */
    const bool plus = strchr(mode, '+') != NULL;
    int flags = plus ? O_RDWR : (mode[0] == 'r') ? O_RDONLY : O_WRONLY;
    if (mode[0] == 'w') flags |= O_CREAT | O_TRUNC;
    if (mode[0] == 'a') flags |= O_CREAT | O_APPEND;
    const int fd = open(path, flags | O_NONBLOCK | O_NOCTTY, 0666);
    struct stat st;
    if (fd < 0) return NULL;
    if (fstat(fd, &st) != 0 || (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode))) {
        close(fd);
        return NULL;
    }
    (void)fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) & ~O_NONBLOCK);
    FILE* f = fdopen(fd, mode);
    if (!f) close(fd);
    return f;
#endif
}

static int found_one(void* user, const char* name) {
    (void)name;
    *(int*)user = 1;
    return 1; /* one is enough */
}

int mon_directory_has_entries(const char* path) {
    int found = 0;
    int r;
    if (!path) return -1;
    r = mon_hf_list(path, found_one, &found);
    if (r == 1) return 0;  /* not there */
    if (r != 0) return -1;
    return found;
}

int mon_remove_empty_directory(const char* path) {
    if (!path) return -1;
    return mon_hf_remove_dir(path);
}
