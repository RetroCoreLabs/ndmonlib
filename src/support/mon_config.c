/*
 * SINTRAN III Configuration Module
 *
 * Stores configuration for SINTRAN file system emulation.
 *
 * Reference: SINTRAN III System Supervisor (ND-830003)
 */

#include "mon_errors.h"
#include "mon_file_rights.h"
#include "mon_path.h"
#include "mon_config.h"
#include "mon_session.h"
#include "mon_clock.h"
#include "mon_file_table.h"
#include <string.h>
#include <strings.h>
#include <stdlib.h>
#include <stdio.h>
#include <ctype.h>
#include "mon_xat.h"   /* mon_json_load_file, mon_json_save_file: JSON files written in one step */

#include "mon_users.h"   /* USERS.JSON for the other parts of the library */
#include "cJSON.h"   /* external/cJSON, or the parent project's cjson_objects (CMakeLists.txt) */

/* Default values */
#define DEFAULT_SINTRAN_ROOT "."
#define DEFAULT_CURRENT_USER "GUEST"
#define DEFAULT_AUTO_SCRATCH_64 1

/* Maximum lengths */
#define MAX_ROOT_PATH MON_ROOT_PATH_MAX
#define MAX_USER_NAME MON_USER_NAME_MAX

/* Static storage */

/* ============================================================
 * SINTRAN Root Directory
 * ============================================================ */

const char* mon_config_get_sintran_root(void) {
    return mon_system()->sintran_root;
}

void mon_config_set_sintran_root(const char* path) {
    if (path && path[0] != '\0') {
        strncpy(mon_system()->sintran_root, path, MAX_ROOT_PATH - 1);
        mon_system()->sintran_root[MAX_ROOT_PATH - 1] = '\0';

        /* Remove trailing slash/backslash if present */
        size_t len = strlen(mon_system()->sintran_root);
        if (len > 1 && (mon_system()->sintran_root[len - 1] == '/' ||
                        mon_system()->sintran_root[len - 1] == '\\')) {
            mon_system()->sintran_root[len - 1] = '\0';
        }
    } else {
        strcpy(mon_system()->sintran_root, DEFAULT_SINTRAN_ROOT);
    }
}

/* ============================================================
 * Current User
 * ============================================================ */

const char* mon_config_get_current_user(void) {
    return mon_session()->user;
}

void mon_config_set_current_user(const char* user) {
    if (user && user[0] != '\0') {
        strncpy(mon_session()->user, user, MAX_USER_NAME - 1);
        mon_session()->user[MAX_USER_NAME - 1] = '\0';
        mon_session()->logged_in = true;

        /* Convert to uppercase */
        for (char* p = mon_session()->user; *p; p++) {
            if (*p >= 'a' && *p <= 'z') {
                *p = *p - 'a' + 'A';
            }
        }
    } else {
        strcpy(mon_session()->user, DEFAULT_CURRENT_USER);
    }
}

/* ============================================================
 * Users (USERS.JSON in the SINTRAN root, see mon_config.h)
 * ============================================================ */

/* An index as the user entry holds it: one byte (directory index byte 36, user index
 * byte 37; NDInsight SINTRAN/Filesystem/on-disk-format/user-entry.md). A whole number
 * from 0 to 255, or no answer. */
static int json_index(const cJSON* item, unsigned* out) {
    double v;
    if (!cJSON_IsNumber(item)) return 0;
    v = item->valuedouble;
    if (v < 0.0 || v > 255.0 || v != (double)(unsigned)v) return 0;
    *out = (unsigned)v;
    return 1;
}

/* The path of USERS.JSON in the SINTRAN root. */
static void user_file_path(char* path, size_t size) {
    snprintf(path, size, "%s/" MON_CONFIG_USER_FILE, mon_system()->sintran_root);
}

/* The whole user file parsed; NULL when it is not there or is not valid JSON. */
/* How many times USERS.JSON was read (mon_config_user_file_loads) */
static unsigned long user_file_loads;

static cJSON* load_user_file(void) {
    char path[MAX_ROOT_PATH + 32];
    user_file_loads++;
    user_file_path(path, sizeof path);
    return mon_json_load_file(path, NULL);
}

unsigned long mon_config_user_file_loads(void) {
    return user_file_loads;
}

/* The first entry of the "users" list whose name is the user (matched without regard
 * to case), or NULL. Shared by every reader of the user file, so they agree on which
 * entry counts. */
static cJSON* find_user(cJSON* root, const char* user) {
    cJSON* users = cJSON_GetObjectItemCaseSensitive(root, "users");
    cJSON* entry;
    char want[MAX_USER_NAME];
    size_t i;
    if (!cJSON_IsArray(users) || !user || strlen(user) >= sizeof want) return NULL;
    for (i = 0; user[i]; i++) want[i] = (char)toupper((unsigned char)user[i]);
    want[i] = '\0';
    cJSON_ArrayForEach(entry, users) {
        const cJSON* name = cJSON_GetObjectItemCaseSensitive(entry, "name");
        char upper[MAX_USER_NAME];
        if (!cJSON_IsString(name) || strlen(name->valuestring) >= sizeof upper) continue;
        for (i = 0; name->valuestring[i]; i++) {
            upper[i] = (char)toupper((unsigned char)name->valuestring[i]);
        }
        upper[i] = '\0';
        if (strcmp(upper, want) == 0) return entry;
    }
    return NULL;
}

/* Both indexes of a user entry; 0 when either is not a whole number 0 to 255. */
static int entry_indexes(const cJSON* entry, unsigned* dir_index, unsigned* user_index) {
    unsigned di, ui;
    if (!json_index(cJSON_GetObjectItemCaseSensitive(entry, "directory_index"), &di) ||
        !json_index(cJSON_GetObjectItemCaseSensitive(entry, "user_index"), &ui))
        return 0;
    if (dir_index) *dir_index = di;
    if (user_index) *user_index = ui;
    return 1;
}

/* Writes the tree to USERS.JSON in one step: the text goes to USERS.JSON.TMP first,
 * then that file takes the place of USERS.JSON, so a reader never sees half a file and
 * a failed write leaves the old file as it was. Every key of the tree is written, so
 * "comment" and keys this library does not read are kept. Returns 1 when written. */
static int save_user_file(const cJSON* root) {
    char path[MAX_ROOT_PATH + 32];
    char tmp[MAX_ROOT_PATH + 40];
    user_file_path(path, sizeof path);
    snprintf(tmp, sizeof tmp, "%s.TMP", path);
    return mon_json_save_private(path, tmp, root);   /* mode 0600: the file holds passwords */
}

/* The three above for the other parts of the library (mon_users.h). */
cJSON* mon_users_load(int* missing) {
    char path[MAX_ROOT_PATH + 32];
    user_file_path(path, sizeof path);
    return mon_json_load_file(path, missing);
}

cJSON* mon_users_find(cJSON* root, const char* user) {
    return find_user(root, user);
}

int mon_users_save(const cJSON* root) {
    return save_user_file(root);
}

int mon_config_get_user_index(const char* user, unsigned* dir_index, unsigned* user_index) {
    cJSON* root;
    const cJSON* entry;
    int found = 0;
    if (!user || !user[0]) return 0;
    root = load_user_file();   /* NULL for no file or bad JSON; find_user then finds nothing */
    entry = find_user(root, user);
    /* The first entry with the name is the answer; a bad index in it is no answer. */
    if (entry) found = entry_indexes(entry, dir_index, user_index);
    cJSON_Delete(root);
    return found;
}

int mon_config_get_default_file_access(const char* user, unsigned* word) {
    cJSON* root;
    const cJSON* entry;
    const cJSON* item;
    int rc = 0;
    if (!user || !user[0]) return 0;
    root = load_user_file();
    entry = find_user(root, user);
    item = entry ? cJSON_GetObjectItemCaseSensitive(entry, MON_CONFIG_DEFAULT_ACCESS_KEY) : NULL;
    if (item) {
        double v = cJSON_IsNumber(item) ? item->valuedouble : -1.0;
        /* bit 15 is not SINTRAN's (RetroIO keeps its own lock there): refused */
        if (v < 0.0 || v > 32767.0 || v != (double)(unsigned)v) {
            rc = -1;
        } else {
            *word = (unsigned)v;
            rc = 1;
        }
    }
    cJSON_Delete(root);
    return rc;
}

int mon_config_get_friends(const char* user, char* text, size_t size) {
    cJSON* root;
    const cJSON* entry;
    const cJSON* item;
    int rc = 0;
    if (!user || !user[0]) return 0;
    root = load_user_file();
    entry = find_user(root, user);
    item = entry ? cJSON_GetObjectItemCaseSensitive(entry, MON_CONFIG_FRIENDS_KEY) : NULL;
    if (item) {
        if (!cJSON_IsString(item) || strlen(item->valuestring) >= size) {
            rc = -1;
        } else {
            memcpy(text, item->valuestring, strlen(item->valuestring) + 1);
            rc = 1;
        }
    }
    cJSON_Delete(root);
    return rc;
}

/* "NAME=LETTERS,,NAME=LETTERS" into the eight slots, an empty item a free slot
 * (mon_config.h). 0; -1 with why. */
static int friends_parse(const char* user, const char* text, MonFriendSlot slots[MON_FRIEND_SLOTS], char* why,
                         size_t why_max) {
    unsigned slot = 0;
    const char* p = text;
    memset(slots, 0, sizeof(MonFriendSlot) * MON_FRIEND_SLOTS);
    for (;;) {
        const char* end = strchr(p, ',');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        while (len && *p == ' ') { p++; len--; }
        while (len && p[len - 1u] == ' ') len--;
        if (len) {
            const char* eq = memchr(p, '=', len);
            char letters[16];
            const size_t nlen = eq ? (size_t)(eq - p) : 0u;
            const size_t llen = eq ? len - nlen - 1u : 0u;
            if (slot == MON_FRIEND_SLOTS || !eq || nlen == 0u || nlen >= sizeof slots[0].name ||
                llen >= sizeof letters) {
                snprintf(why, why_max, MON_CONFIG_USER_FILE ": %s of user %s: an item that is not NAME=LETTERS, "
                         "or more than eight slots", MON_CONFIG_FRIENDS_KEY, user);
                return -1;
            }
            memcpy(letters, eq + 1, llen);
            letters[llen] = '\0';
            if (mon_rights_letters(letters, &slots[slot].bits) != 0) {
                snprintf(why, why_max, MON_CONFIG_USER_FILE ": %s of user %s: letters that are not R W A C D N",
                         MON_CONFIG_FRIENDS_KEY, user);
                return -1;
            }
            memcpy(slots[slot].name, p, nlen);
            slots[slot].name[nlen] = '\0';
            slots[slot].used = true;
        }
        slot++;
        if (!end) break;
        p = end + 1;
    }
    return 0;
}

int mon_config_read_friend_slots(const char* user, MonFriendSlot slots[MON_FRIEND_SLOTS], char* why,
                                 size_t why_max) {
    char list[512];
    const int rc = mon_config_get_friends(user, list, sizeof list);
    if (rc < 0) {
        snprintf(why, why_max, MON_CONFIG_USER_FILE ": %s of user %s is not text", MON_CONFIG_FRIENDS_KEY, user);
        return -1;
    }
    if (rc == 0) list[0] = '\0';
    return friends_parse(user, list, slots, why, why_max);
}

/* R W A C D in that order, or N (the letters RetroIO writes, NdfsPropertyBagKeys.Friends). */
static void friend_letters(unsigned bits, char* out) {
    static const char order[] = "RWACD";
    size_t n = 0;
    for (unsigned i = 0; i < 5u; i++) {
        if (bits & (1u << i)) out[n++] = order[i];
    }
    if (n == 0u) out[n++] = 'N';
    out[n] = '\0';
}

int mon_config_write_friend_slots(const char* user, const MonFriendSlot slots[MON_FRIEND_SLOTS], char* why,
                                  size_t why_max) {
    char text[MON_FRIEND_SLOTS * 32];
    size_t n = 0;
    int last = -1, result = -1;
    cJSON* root = load_user_file();
    cJSON* entry = find_user(root, user);
    for (int i = 0; i < (int)MON_FRIEND_SLOTS; i++) {
        if (slots[i].used) last = i;
    }
    for (int i = 0; i <= last; i++) {
        char letters[8];
        if (i) text[n++] = ',';
        if (!slots[i].used) continue;
        friend_letters(slots[i].bits, letters);
        n += (size_t)snprintf(text + n, sizeof text - n, "%s=%s", slots[i].name, letters);
    }
    text[n] = '\0';
    if (!entry) {
        snprintf(why, why_max, MON_CONFIG_USER_FILE " is not there or has no user %s", user);
        goto done;
    }
    cJSON_DeleteItemFromObjectCaseSensitive(entry, MON_CONFIG_FRIENDS_KEY);
    if (last >= 0 && !cJSON_AddStringToObject(entry, MON_CONFIG_FRIENDS_KEY, text)) {
        snprintf(why, why_max, "no memory");
        goto done;
    }
    if (!save_user_file(root)) {
        snprintf(why, why_max, MON_CONFIG_USER_FILE " could not be written");
        goto done;
    }
    result = 0;
done:
    cJSON_Delete(root);
    return result;
}

/* A page count of the user entry: a whole JSON number 0 to 2147483647, or no answer. */
static int json_pages(const cJSON* item, int64_t* out) {
    double v;
    if (!cJSON_IsNumber(item)) return 0;
    v = item->valuedouble;
    if (v < 0.0 || v > 2147483647.0 || v != (double)(int64_t)v) return 0;
    *out = (int64_t)v;
    return 1;
}

int mon_config_change_pages_used(const char* user, int32_t pages) {
    cJSON* root;
    cJSON* entry;
    cJSON* used_item;
    int64_t reserved, used, now;
    int result = MON_PAGES_NOT_KNOWN;
    if (!user || !user[0]) return MON_PAGES_NOT_KNOWN;
    root = load_user_file();
    entry = find_user(root, user);
    used_item = entry ? cJSON_GetObjectItemCaseSensitive(entry, MON_CONFIG_PAGES_USED_KEY) : NULL;
    if (!entry ||
        !json_pages(cJSON_GetObjectItemCaseSensitive(entry, MON_CONFIG_PAGES_RESERVED_KEY), &reserved) ||
        !json_pages(used_item, &used))
        goto done;
    /* CUSED 55216B-55235B: the used double word (user entry 32-35) plus the change, then the
     * reserved double word (28-31) minus that; JAP 55235B: not negative stores it (55242B
     * STD ,X 45, then WUSER), negative gives 075B (55237B SAA 75). The sum and the difference
     * are 32-bit on the machine; they are worked out in 64 bits here and taken back to 32 bits,
     * so a sum that passes 2^31 is negative there as it is on the ND-100. */
    now = (int64_t)(int32_t)(uint32_t)(used + (int64_t)pages);
    if ((int32_t)(uint32_t)(reserved - now) < 0) {
        result = MON_PAGES_OVER;
        goto done;
    }
    if (now < 0) goto done; /* only a negative change can get here: not measured, no answer */
    cJSON_SetNumberValue(used_item, (double)now);
    if (save_user_file(root)) result = MON_PAGES_CHANGED;
done:
    cJSON_Delete(root);
    return result;
}

int mon_config_get_user_name(unsigned dir_index, unsigned user_index, char* name, size_t size) {
    cJSON* root;
    const cJSON* users;
    const cJSON* entry;
    int result = 0;
    int dir_seen = 0;
    if (!name || size == 0) return 0;
    root = load_user_file();
    users = cJSON_GetObjectItemCaseSensitive(root, "users");
    if (!cJSON_IsArray(users)) goto done;
    cJSON_ArrayForEach(entry, users) {
        const cJSON* n = cJSON_GetObjectItemCaseSensitive(entry, "name");
        unsigned di, ui;
        if (!cJSON_IsString(n) || !entry_indexes(entry, &di, &ui) || di != dir_index) continue;
        dir_seen = 1;
        if (ui != user_index) continue;
        if (strlen(n->valuestring) >= size) goto done;
        strcpy(name, n->valuestring);
        result = MON_USER_NAME_FOUND;
        goto done;
    }
    result = dir_seen ? MON_USER_NAME_NO_USER : MON_USER_NAME_NO_DIR;
done:
    cJSON_Delete(root);
    return result;
}

/* Object indexes, the "object_indexes" object of a user (docs/users-json.md).
 *
 * SINTRAN III gives the slot of the file's object entry in the user's object file
 * (217B GetAllFileIndexes; measured on lane 2, nd-lang docs/measurements/
 * moncall-217b-2026-11-30.md). The host tree has no object file, so a file gets its
 * number the first time a monitor call asks for it: the lowest number from 0 that no
 * other file of the user holds in USERS.JSON. It is stored there, so the file keeps it
 * across runs. These numbers do not match the slots a real disk would give: an
 * emulator choice the owner accepted (2026-11-30). */

/* The key of a file: NAME:TYPE in capitals. 0 when it does not fit. */
static int object_key(const char* name_type, char* key, size_t size) {
    size_t i;
    if (!name_type || !name_type[0] || strlen(name_type) >= size) return 0;
    for (i = 0; name_type[i]; i++) key[i] = (char)toupper((unsigned char)name_type[i]);
    key[i] = '\0';
    return 1;
}

/* An object index as the user's object file holds it: a whole number 0 to 65535. */
static int json_object_index(const cJSON* item, unsigned* out) {
    double v;
    if (!cJSON_IsNumber(item)) return 0;
    v = item->valuedouble;
    if (v < 0.0 || v > 65535.0 || v != (double)(unsigned)v) return 0;
    *out = (unsigned)v;
    return 1;
}

int mon_config_get_object_index(const char* user, const char* name_type,
                                unsigned* dir_index, unsigned* user_index,
                                unsigned* object_index) {
    char key[64];
    cJSON* root;
    cJSON* entry;
    cJSON* objects;
    cJSON* item;
    unsigned di, ui, obj = 0, n;
    int result = 0;

    if (!user || !user[0] || !object_key(name_type, key, sizeof key)) return 0;
    root = load_user_file();
    entry = find_user(root, user);
    if (!entry || !entry_indexes(entry, &di, &ui)) goto done;

    objects = cJSON_GetObjectItemCaseSensitive(entry, "object_indexes");
    if (objects && !cJSON_IsObject(objects)) goto done;   /* a broken list: no answer */
    if (objects) {
        /* Every number in the list must be good, or the lowest free one is not known. */
        cJSON_ArrayForEach(item, objects) {
            if (!json_object_index(item, &n)) goto done;
        }
        item = cJSON_GetObjectItemCaseSensitive(objects, key);
        if (item) {
            json_object_index(item, &obj);
            result = 1;
            goto done;
        }
    } else {
        objects = cJSON_AddObjectToObject(entry, "object_indexes");
        if (!objects) goto done;
    }

    /* First sight: the lowest number no file of the user holds. */
    for (;;) {
        int taken = 0;
        cJSON_ArrayForEach(item, objects) {
            if (json_object_index(item, &n) && n == obj) {
                taken = 1;
                break;
            }
        }
        if (!taken) break;
        if (++obj > 65535u) goto done;
    }
    if (!cJSON_AddNumberToObject(objects, key, (double)obj)) goto done;
    result = save_user_file(root);

done:
    if (result) {
        if (dir_index) *dir_index = di;
        if (user_index) *user_index = ui;
        if (object_index) *object_index = obj;
    }
    cJSON_Delete(root);
    return result;
}

int mon_config_object_index_table(const char* user, MonObjectIndexFn fn, void* arg) {
    cJSON* root;
    cJSON* entry;
    cJSON* objects;
    cJSON* item;
    unsigned di, ui, n;
    int result = 0;
    if (!user || !user[0] || !fn) return 0;
    root = load_user_file();
    entry = find_user(root, user);
    if (!entry || !entry_indexes(entry, &di, &ui)) goto done;
    objects = cJSON_GetObjectItemCaseSensitive(entry, "object_indexes");
    if (objects && !cJSON_IsObject(objects)) goto done;   /* a broken list: no answer, as mon_config_get_object_index */
    if (objects) {
        cJSON_ArrayForEach(item, objects) {
            if (!item->string || !json_object_index(item, &n)) goto done;
        }
        cJSON_ArrayForEach(item, objects) {
            (void)json_object_index(item, &n);
            fn(arg, item->string, n);
        }
    }
    result = 1;
done:
    cJSON_Delete(root);
    return result;
}

int mon_config_forget_object_index(const char* user, const char* name_type) {
    char key[64];
    cJSON* root;
    cJSON* entry;
    cJSON* objects;
    int result = 1;
    if (!user || !user[0] || !object_key(name_type, key, sizeof key)) return 1;
    root = load_user_file();
    entry = find_user(root, user);
    objects = entry ? cJSON_GetObjectItemCaseSensitive(entry, "object_indexes") : NULL;
    if (cJSON_IsObject(objects) && cJSON_GetObjectItemCaseSensitive(objects, key)) {
        cJSON_DeleteItemFromObjectCaseSensitive(objects, key);
        result = save_user_file(root);
    }
    cJSON_Delete(root);
    return result;
}

int mon_config_rename_object_index(const char* user, const char* name_type, const char* new_name_type) {
    char key[64], new_key[64];
    cJSON* root;
    cJSON* entry;
    cJSON* objects;
    cJSON* item;
    int result = 1;
    if (!object_key(name_type, key, sizeof key) || !object_key(new_name_type, new_key, sizeof new_key)) return 0;
    root = load_user_file();
    entry = find_user(root, user);
    objects = entry ? cJSON_GetObjectItemCaseSensitive(entry, "object_indexes") : NULL;
    item = cJSON_IsObject(objects) ? cJSON_DetachItemFromObjectCaseSensitive(objects, key) : NULL;
    if (item) {
        cJSON_DeleteItemFromObjectCaseSensitive(objects, new_key);
        if (cJSON_AddItemToObject(objects, new_key, item)) {
            result = save_user_file(root);
        } else {
            cJSON_Delete(item);
            result = 0;
        }
    }
    cJSON_Delete(root);
    return result;
}

bool mon_config_user_has_no_pages(const char* user) {
    cJSON* root = load_user_file();
    const cJSON* entry = find_user(root, user);
    const cJSON* item = entry ? cJSON_GetObjectItemCaseSensitive(entry, "ndfs.pages_reserved") : NULL;
    const bool none = cJSON_IsNumber(item) && item->valuedouble == 0.0;
    cJSON_Delete(root);
    return none;
}

int mon_config_create_user(const char* name, char* why, size_t why_max) {
    bool taken[256] = {false};
    char path[MAX_ROOT_PATH + 80];
    cJSON* root = load_user_file();
    cJSON* users = cJSON_GetObjectItemCaseSensitive(root, "users");
    cJSON* entry;
    cJSON* made;
    unsigned slot = 0;
    int result = -1;
    if (!cJSON_IsArray(users)) {
        snprintf(why, why_max, "the SINTRAN root has no readable " MON_CONFIG_USER_FILE);
        goto done;
    }
    if (find_user(root, name)) {
        result = MON_ERR_USER_ALREADY_EXISTS;
        goto done;
    }
    cJSON_ArrayForEach(entry, users) {
        unsigned d, u;
        if (!entry_indexes(entry, &d, &u)) {
            snprintf(why, why_max, MON_CONFIG_USER_FILE " has a user with no directory_index and "
                                   "user_index: the free slots are not known");
            goto done;
        }
        if (d == 0u) taken[u] = true;
    }
    while (slot < 256u && taken[slot]) slot++;
    if (slot == 256u) {
        snprintf(why, why_max, "CREATE-USER with no free slot was not measured");
        goto done;
    }
    made = cJSON_CreateObject();
    if (!made || !cJSON_AddStringToObject(made, "name", name) ||
        !cJSON_AddNumberToObject(made, "directory_index", 0.0) ||
        !cJSON_AddNumberToObject(made, "user_index", (double)slot) ||
        !cJSON_AddNumberToObject(made, "ndfs.pages_reserved", 0.0) ||
        !cJSON_AddNumberToObject(made, "ndfs.pages_used", 0.0) ||
        !cJSON_AddNumberToObject(made, MON_CONFIG_DEFAULT_ACCESS_KEY, (double)MON_RIGHTS_WORD(0u, 0x1Fu, 0x1Fu)) ||
        /* USER-STATISTICS of a new user showed CREATED with the clock's time (lane 2, 2026-12-03);
         * user entry bytes 20-23, RetroIO key UserDateCreated */
        !cJSON_AddNumberToObject(made, "ndfs.user_date_created", (double)mon_nd_date_of(mon_clock_now())) ||
        /* CREATE-USER M55NEW on lane 2 left byte 1 (enter count) 0 and bytes 24-27 (last entered) 0
         * (nd-lang docs/measurements/create-user-entry-and-escape-function-2026-12-09.md) */
        !cJSON_AddNumberToObject(made, MON_CONFIG_ENTER_COUNT_KEY, 0.0) ||
        !cJSON_AddNumberToObject(made, MON_CONFIG_LAST_ENTERED_KEY, 0.0) ||
        !cJSON_AddItemToArray(users, made)) {
        cJSON_Delete(made);
        snprintf(why, why_max, "no memory");
        goto done;
    }
    snprintf(path, sizeof path, "%s/%s", mon_system()->sintran_root, name);
    if (mon_ensure_directory(path) != 0) {
        snprintf(why, why_max, "the host folder of the user could not be made");
        goto done;
    }
    if (!save_user_file(root)) {
        snprintf(why, why_max, MON_CONFIG_USER_FILE " could not be written");
        goto done;
    }
    result = 0;
done:
    cJSON_Delete(root);
    return result;
}

int mon_config_get_unreserved_pages(int64_t* pages) {
    cJSON* root = load_user_file();
    const int ok = pages && json_pages(cJSON_GetObjectItemCaseSensitive(root, MON_CONFIG_UNRESERVED_KEY), pages);
    cJSON_Delete(root);
    return ok;
}

int mon_config_set_unreserved_pages(int64_t pages) {
    cJSON* root = load_user_file();
    cJSON* item;
    int ok = 0;
    if (!root || pages < 0 || pages > 2147483647) goto done;
    item = cJSON_GetObjectItemCaseSensitive(root, MON_CONFIG_UNRESERVED_KEY);
    if (item) cJSON_SetNumberValue(item, (double)pages);
    else if (!cJSON_AddNumberToObject(root, MON_CONFIG_UNRESERVED_KEY, (double)pages)) goto done;
    ok = save_user_file(root);
done:
    cJSON_Delete(root);
    return ok;
}

/* "ndfs.object_blocks" of a user entry: 1 and the count when absent (1) or a whole number 1 to 16; 0 else. */
static int entry_object_blocks(const cJSON* entry, unsigned* blocks) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(entry, MON_CONFIG_OBJECT_BLOCKS_KEY);
    double v;
    if (!item) {
        *blocks = 1u;
        return 1;
    }
    if (!cJSON_IsNumber(item)) return 0;
    v = item->valuedouble;
    if (v < 1.0 || v > (double)MON_CONFIG_OBJECT_BLOCKS_MAX || v != (double)(unsigned)v) return 0;
    *blocks = (unsigned)v;
    return 1;
}

int mon_config_get_object_blocks(const char* user, unsigned* blocks) {
    cJSON* root = load_user_file();
    const cJSON* entry = find_user(root, user);
    unsigned b = 0;
    const int ok = entry && blocks && entry_object_blocks(entry, &b);
    if (ok) *blocks = b;
    cJSON_Delete(root);
    return ok;
}

int mon_config_set_default_file_access(const char *user, unsigned word, char *why, size_t why_max)
{
    cJSON *root = load_user_file();
    cJSON *entry = find_user(root, user);
    cJSON *item;
    int result = -1;
    if (!entry || word > 077777u)
    {
        snprintf(why, why_max,
                 "the user is not in " MON_CONFIG_USER_FILE " or the access word is above 077777B");
        goto done;
    }
    item = cJSON_GetObjectItemCaseSensitive(entry, MON_CONFIG_DEFAULT_ACCESS_KEY);
    if (item)
        cJSON_SetNumberValue(item, (double)word);
    else if (!cJSON_AddNumberToObject(entry, MON_CONFIG_DEFAULT_ACCESS_KEY, (double)word))
    {
        snprintf(why, why_max, "out of memory");
        goto done;
    }
    if (!save_user_file(root))
    {
        snprintf(why, why_max, MON_CONFIG_USER_FILE " could not be written");
        goto done;
    }
    result = 0;
done:
    cJSON_Delete(root);
    return result;
}

int mon_config_give_object_blocks(const char* user, unsigned n, char* why, size_t why_max) {
    cJSON* root = load_user_file();
    cJSON* entry = find_user(root, user);
    cJSON* item;
    unsigned have = 0;
    int result = -1;
    if (!entry || !entry_object_blocks(entry, &have)) {
        snprintf(why, why_max, "the user is not in " MON_CONFIG_USER_FILE " or its " MON_CONFIG_OBJECT_BLOCKS_KEY
                               " is not 1 to 16");
        goto done;
    }
    if (have + n > MON_CONFIG_OBJECT_BLOCKS_MAX) {
        snprintf(why, why_max, "more than 16 object blocks");
        goto done;
    }
    item = cJSON_GetObjectItemCaseSensitive(entry, MON_CONFIG_OBJECT_BLOCKS_KEY);
    if (item) cJSON_SetNumberValue(item, (double)(have + n));
    else if (!cJSON_AddNumberToObject(entry, MON_CONFIG_OBJECT_BLOCKS_KEY, (double)(have + n))) {
        snprintf(why, why_max, "out of memory");
        goto done;
    }
    if (!save_user_file(root)) {
        snprintf(why, why_max, MON_CONFIG_USER_FILE " could not be written");
        goto done;
    }
    result = 0;
done:
    cJSON_Delete(root);
    return result;
}

int mon_config_get_pages_reserved(const char* user, int64_t* pages) {
    cJSON* root = load_user_file();
    const cJSON* entry = find_user(root, user);
    const int ok = entry && pages &&
                   json_pages(cJSON_GetObjectItemCaseSensitive(entry, MON_CONFIG_PAGES_RESERVED_KEY), pages);
    cJSON_Delete(root);
    return ok;
}

int mon_config_get_user_pages(const char* user, int64_t* reserved, int64_t* used) {
    cJSON* root;
    const cJSON* entry;
    int64_t r, u;
    int result = MON_USER_PAGES_NOT_KNOWN;
    if (!user || !user[0] || !reserved || !used) return MON_USER_PAGES_NOT_KNOWN;
    root = load_user_file();
    entry = find_user(root, user);
    /* Only read: the tree is thrown away, the file is never saved here. */
    if (entry && json_pages(cJSON_GetObjectItemCaseSensitive(entry, MON_CONFIG_PAGES_RESERVED_KEY), &r) &&
        json_pages(cJSON_GetObjectItemCaseSensitive(entry, MON_CONFIG_PAGES_USED_KEY), &u)) {
        *reserved = r;
        *used = u;
        result = MON_USER_PAGES_KNOWN;
    }
    cJSON_Delete(root);
    return result;
}

int mon_config_move_user_space(const char* user, int64_t pages, char* why, size_t why_max) {
    cJSON* root = load_user_file();
    cJSON* entry = find_user(root, user);
    cJSON* res_item = entry ? cJSON_GetObjectItemCaseSensitive(entry, MON_CONFIG_PAGES_RESERVED_KEY) : NULL;
    cJSON* free_item = cJSON_GetObjectItemCaseSensitive(root, MON_CONFIG_UNRESERVED_KEY);
    int64_t reserved, unreserved;
    int result = -1;
    /* No stored unreserved count: the count is worked out from the users' reserves (DIRECTORY-STATISTICS, BUGS
     * M174), so only the user's reserve changes. */
    const int stored = free_item != NULL;
    if (!json_pages(res_item, &reserved) || (stored && !json_pages(free_item, &unreserved))) {
        snprintf(why, why_max, "USERS.JSON has no whole " MON_CONFIG_PAGES_RESERVED_KEY " for the user or no whole "
                               MON_CONFIG_UNRESERVED_KEY);
        goto done;
    }
    if (!stored) unreserved = pages;
    if (reserved + pages < 0 || unreserved - pages < 0 || reserved + pages > 2147483647 ||
        unreserved - pages > 2147483647) {
        snprintf(why, why_max, "a page count outside 0 to 2147483647 after the move");
        goto done;
    }
    cJSON_SetNumberValue(res_item, (double)(reserved + pages));
    if (stored) cJSON_SetNumberValue(free_item, (double)(unreserved - pages));
    if (!save_user_file(root)) {
        snprintf(why, why_max, MON_CONFIG_USER_FILE " could not be written");
        goto done;
    }
    result = 0;
done:
    cJSON_Delete(root);
    return result;
}

int mon_config_delete_user(const char* name, char* why, size_t why_max) {
    char path[MAX_ROOT_PATH + 80];
    cJSON* root = load_user_file();
    cJSON* users = cJSON_GetObjectItemCaseSensitive(root, "users");
    cJSON* entry = find_user(root, name);
    cJSON* free_item = cJSON_GetObjectItemCaseSensitive(root, MON_CONFIG_UNRESERVED_KEY);
    int64_t reserved = 0, unreserved;
    int result = -1;
    if (!cJSON_IsArray(users) || !entry) {
        snprintf(why, why_max, "the user is not in " MON_CONFIG_USER_FILE);
        goto done;
    }
    (void)json_pages(cJSON_GetObjectItemCaseSensitive(entry, MON_CONFIG_PAGES_RESERVED_KEY), &reserved);
    if (reserved > 0) {
        /* the reserved pages go back to the unreserved pages (lane 2: TSTA's 98) */
        if (!json_pages(free_item, &unreserved) || unreserved + reserved > 2147483647) {
            snprintf(why, why_max, "DELETE-USER of a user with reserved pages, and USERS.JSON has no "
                                   MON_CONFIG_UNRESERVED_KEY);
            goto done;
        }
        cJSON_SetNumberValue(free_item, (double)(unreserved + reserved));
    }
    snprintf(path, sizeof path, "%s/%s", mon_system()->sintran_root, name);
    cJSON_DetachItemViaPointer(users, entry);
    cJSON_Delete(entry);
    if (!save_user_file(root)) {
        snprintf(why, why_max, MON_CONFIG_USER_FILE " could not be written");
        goto done;
    }
    if (mon_remove_empty_directory(path) != 0) {
        snprintf(why, why_max, "the host folder of the user could not be removed");
        goto done;
    }
    result = 0;
done:
    cJSON_Delete(root);
    return result;
}

/* ============================================================
 * Auto Scratch File 64
 * ============================================================ */

int mon_config_get_auto_scratch_64(void) {
    return mon_system()->auto_scratch_64;
}

void mon_config_set_auto_scratch_64(int enabled) {
    mon_system()->auto_scratch_64 = enabled ? 1 : 0;
}

/* ============================================================
 * The ND-100 machine (262B)
 * ============================================================ */

int mon_config_set_nd100_machine(int cpu, int fpu, char* why, size_t why_max) {
    if (cpu != 100 && cpu != 110 && cpu != 120) {
        if (why && why_max) snprintf(why, why_max, "ND-100 CPU %d: 100, 110 or 120", cpu);
        return -1;
    }
    if (fpu != 32 && fpu != 48) {
        if (why && why_max) snprintf(why, why_max, "ND-100 floating point %d: 32 or 48 bits", fpu);
        return -1;
    }
    mon_system()->nd100_cpu = cpu;
    mon_system()->nd100_fpu = fpu;
    return 0;
}

void mon_config_get_nd100_machine(int* cpu, int* fpu) {
    if (cpu) *cpu = mon_system()->nd100_cpu;
    if (fpu) *fpu = mon_system()->nd100_fpu;
}

/* ============================================================
 * The ND-500 machine (60B)
 * ============================================================ */

int mon_config_set_nd500_machine(int model, unsigned micro, char* why, size_t why_max) {
    /* The ND-5000 models of ND-05.017.01 and ND-895061 */
    if (model != 5200 && model != 5400 && model != 5500 && model != 5700 && model != 5800 && model != 5830 &&
        model != 5850) {
        if (why && why_max) snprintf(why, why_max, "ND-500 model %d: 5200, 5400, 5500, 5700, 5800, 5830 or 5850", model);
        return -1;
    }
    if (micro < 1u || micro > 037777u) {
        if (why && why_max) snprintf(why, why_max, "ND-500 microprogram number %u: 1 to 16383", micro);
        return -1;
    }
    mon_system()->nd500_model = model;
    mon_system()->nd500_micro = micro;
    return 0;
}

void mon_config_get_nd500_machine(int* model, unsigned* micro) {
    if (model) *model = mon_system()->nd500_model;
    if (micro) *micro = mon_system()->nd500_micro;
}

/* ============================================================
 * Reset
 * ============================================================ */

/* ============================================================
 * Running domain (421B GetActiveSegment)
 * ============================================================ */


void mon_config_set_domain(const MonDomainInfo* info) {
    memset(&mon_program()->domain, 0, sizeof mon_program()->domain);
    if (info && info->known) {
        mon_session()->run_number++;
        mon_program()->domain = *info;
        mon_program()->domain.owner[sizeof mon_program()->domain.owner - 1] = '\0';
        mon_program()->domain.name[sizeof mon_program()->domain.name - 1] = '\0';
        /* The front end has placed this domain: its files are counted as opened for read
         * (mon_file_domain_loaded; nd-lang docs/measurements/domain-load-object-entry-2026-12-09.md).
         * nd500x's nd500_run.c is the only caller with a domain, once for each program it places. */
        mon_file_domain_loaded(info);
    }
}

unsigned mon_config_get_run_number(void) { return mon_session()->run_number; }

void mon_config_get_domain(MonDomainInfo* info) {
    if (info) *info = mon_program()->domain;
}

/* ============================================================
 * The user entry (MON 44B) and the log-in count (mon_config.h)
 * ============================================================ */

/* A whole JSON number from 0 to max, or no answer. */
static int json_u32(const cJSON* item, double max, uint32_t* out) {
    double v;
    if (!cJSON_IsNumber(item)) return 0;
    v = item->valuedouble;
    if (v < 0.0 || v > max || v != (double)(uint32_t)v) return 0;
    *out = (uint32_t)v;
    return 1;
}

static void put_be16(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void put_be32(uint8_t* p, uint32_t v) {
    put_be16(p, v >> 16);
    put_be16(p + 2, v);
}

/* The value of `key` in the entry of `user`, from 0 to max; -1 with why naming the key. */
static int entry_u32(const cJSON* entry, const char* user, const char* key, double max, uint32_t* out,
                     char* why, size_t why_max) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(entry, key);
    if (json_u32(item, max, out)) return 0;
    snprintf(why, why_max, MON_CONFIG_USER_FILE ": %s of user %s is %s", key, user,
             item ? "not a whole number in its range" : "not there");
    return -1;
}

/* Bytes 48-63: "NAME=LETTERS,..." as eight words, filled from the first; the rest 0. */
static int entry_friends(cJSON* root, const cJSON* entry, const char* user, uint8_t* out, char* why,
                         size_t why_max) {
    const cJSON* item = cJSON_GetObjectItemCaseSensitive(entry, MON_CONFIG_FRIENDS_KEY);
    char list[512];
    unsigned slot = 0;
    memset(out, 0, 16);
    if (!item) return 0; /* no friends, as the file rights read it (mon_file_rights.c friend_mask) */
    if (!cJSON_IsString(item) || strlen(item->valuestring) >= sizeof list) {
        snprintf(why, why_max, MON_CONFIG_USER_FILE ": %s of user %s is not text", MON_CONFIG_FRIENDS_KEY, user);
        return -1;
    }
    memcpy(list, item->valuestring, strlen(item->valuestring) + 1u);
    {
        /* An empty item is a free slot, 0 (DELETE-FRIEND leaves the slot free; mon_config.h) */
        MonFriendSlot slots[MON_FRIEND_SLOTS];
        if (friends_parse(user, list, slots, why, why_max) != 0) return -1;
        for (slot = 0; slot < MON_FRIEND_SLOTS; slot++) {
            unsigned index;
            const cJSON* friend_entry;
            if (!slots[slot].used) continue;
            friend_entry = find_user(root, slots[slot].name);
            if (!friend_entry || !entry_indexes(friend_entry, NULL, &index)) {
                snprintf(why, why_max, MON_CONFIG_USER_FILE ": %s of user %s: a friend that is no user with an index",
                         MON_CONFIG_FRIENDS_KEY, user);
                return -1;
            }
            /* SYSTEM's friend RT (5) with R W A C: 107405B (lane-2 pack, 44B case A) */
            put_be16(out + 2u * slot, 0x8000u | ((slots[slot].bits & 0x1Fu) << 8) | index);
        }
    }
    return 0;
}

int mon_config_user_entry(const char* user, uint8_t e[64], char* why, size_t why_max) {
    cJSON* root = load_user_file();
    const cJSON* entry = find_user(root, user);
    const cJSON* name = entry ? cJSON_GetObjectItemCaseSensitive(entry, "name") : NULL;
    const cJSON* word = entry ? cJSON_GetObjectItemCaseSensitive(entry, "ndfs.password") : NULL;
    uint32_t count, created, entered, reserved, used, access, pw = 0;
    unsigned dir, idx;
    int rc = -1;
    memset(e, 0, 64);
    if (!entry || !cJSON_IsString(name)) {
        snprintf(why, why_max, MON_CONFIG_USER_FILE " does not name user %s", user);
        goto done;
    }
    /* At most 16 characters: CREATE-USER refuses 17 with TOO LONG PARAMETER (nd-lang
     * docs/measurements/user-entry-16-characters-lane2-2026-12-21.md section 1). */
    if (strlen(name->valuestring) > 16u)
    {
        snprintf(why, why_max,
                 "a user name of more than 16 characters, which SINTRAN III does not make");
        goto done;
    }
    if (!entry_indexes(entry, &dir, &idx)) {
        snprintf(why, why_max, MON_CONFIG_USER_FILE ": directory_index or user_index of user %s is not 0 to 255", user);
        goto done;
    }
    /* ndfs.password not there: no password, word 0 (docs/users-json.md, Passwords) */
    if (word && !json_u32(word, 65535.0, &pw)) {
        snprintf(why, why_max, MON_CONFIG_USER_FILE ": ndfs.password of user %s is not 0 to 65535", user);
        goto done;
    }
    if (entry_u32(entry, user, MON_CONFIG_ENTER_COUNT_KEY, 255.0, &count, why, why_max) ||
        entry_u32(entry, user, MON_CONFIG_DATE_CREATED_KEY, 4294967295.0, &created, why, why_max) ||
        entry_u32(entry, user, MON_CONFIG_LAST_ENTERED_KEY, 4294967295.0, &entered, why, why_max) ||
        entry_u32(entry, user, MON_CONFIG_PAGES_RESERVED_KEY, 2147483647.0, &reserved, why, why_max) ||
        entry_u32(entry, user, MON_CONFIG_PAGES_USED_KEY, 2147483647.0, &used, why, why_max) ||
        entry_u32(entry, user, MON_CONFIG_DEFAULT_ACCESS_KEY, 32767.0, &access, why, why_max) ||
        entry_friends(root, entry, user, e + 48, why, why_max))
        goto done;
    e[0] = 0x81u; /* 100401B, 100402B, 100400B: every entry read with 44B */
    e[1] = (uint8_t)count;
    size_t i;
    for (i = 0; name->valuestring[i]; i++) e[2u + i] = (uint8_t)toupper((unsigned char)name->valuestring[i]);
    /* A name of 16 characters fills bytes 2-17 with no apostrophe after it (USER-ENVIRONMENT, probe UE44 on
     * lane 2); a shorter one ends with an apostrophe. */
    if (i < 16u)
        e[2u + i] = 047u;
    put_be16(e + 18, pw);
    put_be32(e + 20, created);
    put_be32(e + 24, entered);
    put_be32(e + 28, reserved);
    put_be32(e + 32, used);
    e[36] = (uint8_t)dir;
    e[37] = (uint8_t)idx;
    put_be16(e + 40, access);
    /* bytes 42-45 hold the user index after the user's log-in (LANE2 000011B twice, SYSTEM 0) */
    put_be16(e + 42, idx);
    put_be16(e + 44, idx);
    rc = 0;
done:
    cJSON_Delete(root);
    return rc;
}

int mon_config_users_clear_enter_counts(void)
{
    cJSON *root = load_user_file();
    cJSON *users = root ? cJSON_GetObjectItemCaseSensitive(root, "users") : NULL;
    int ok = 0;
    if (!cJSON_IsArray(users))
        goto done;
    for (cJSON *u = users->child; u != NULL; u = u->next)
    {
        cJSON *count = cJSON_GetObjectItemCaseSensitive(u, MON_CONFIG_ENTER_COUNT_KEY);
        if (count && cJSON_IsNumber(count))
            cJSON_SetNumberValue(count, 0.0);
    }
    ok = save_user_file(root);
done:
    cJSON_Delete(root);
    return ok;
}

int mon_config_user_entered(const char* user, int step) {
    cJSON* root = load_user_file();
    cJSON* entry = find_user(root, user);
    cJSON* count = entry ? cJSON_GetObjectItemCaseSensitive(entry, MON_CONFIG_ENTER_COUNT_KEY) : NULL;
    uint32_t n;
    int ok = 0;
    if (!entry) goto done;
    if (json_u32(count, 255.0, &n)) {
        if (step > 0 && n < 255u) cJSON_SetNumberValue(count, (double)(n + 1u));
        if (step < 0 && n > 0u) cJSON_SetNumberValue(count, (double)(n - 1u));
    }
    if (step == 1)
    {
        const double now = (double)mon_nd_date_of(mon_clock_now());
        cJSON* at = cJSON_GetObjectItemCaseSensitive(entry, MON_CONFIG_LAST_ENTERED_KEY);
        if (at && cJSON_IsNumber(at)) cJSON_SetNumberValue(at, now);
        else if (at) goto done; /* a value of the wrong form is left for 44B to name */
        else if (!cJSON_AddNumberToObject(entry, MON_CONFIG_LAST_ENTERED_KEY, now)) goto done;
    }
    ok = save_user_file(root);
done:
    cJSON_Delete(root);
    return ok;
}

void mon_config_reset(void) {
    strcpy(mon_system()->sintran_root, DEFAULT_SINTRAN_ROOT);
    strcpy(mon_session()->user, DEFAULT_CURRENT_USER);
    mon_session()->logged_in = false;
    mon_system()->auto_scratch_64 = DEFAULT_AUTO_SCRATCH_64;
    memset(&mon_program()->domain, 0, sizeof mon_program()->domain);
}

int mon_config_get_user_at(size_t index, char* name, size_t size) {
    cJSON* root;
    const cJSON* users;
    const cJSON* entry;
    size_t k = 0;
    int result = 0;
    if (!name || size == 0) return 0;
    root = load_user_file();
    users = cJSON_GetObjectItemCaseSensitive(root, "users");
    if (!cJSON_IsArray(users)) goto done;
    cJSON_ArrayForEach(entry, users) {
        const cJSON* n = cJSON_GetObjectItemCaseSensitive(entry, "name");
        if (!cJSON_IsString(n)) continue;
        if (k++ != index) continue;
        if (strlen(n->valuestring) >= size) goto done;
        strcpy(name, n->valuestring);
        result = 1;
        goto done;
    }
done:
    cJSON_Delete(root);
    return result;
}

/* shortened: a name that is the start of one user only is that user (213B, nd-lang probe MONFH:
 * RON gave RONNY, UTIL gave UTILITY); without it that case is -1 (not measured for 44B). */
static int user_match(const char* text, size_t len, char* name, size_t size, char* why, size_t why_max,
                      int shortened) {
    static const char dir[] = "PACK-ONE:";
    char at[128];
    char fit[128] = "";
    unsigned fits = 0;
    size_t i = 0;
    /* A ':' with no directory name before it is the user name alone (44B on lane 2, nd-lang probe M44C, boot 8a
     * 2026-12-25: :SYSTEM gave SYSTEM's entry, ':' alone 045B, :NOSUCH 047B; BUGS M222). "::" (021B on lane 2) is
     * not taken here: it goes on to the directory check below and stops by name. */
    if (len > 0u && text[0] == ':' && (len == 1u || text[1] != ':')) {
        text++;
        len--;
    }
    if (memchr(text, ':', len)) {
        if (len <= sizeof dir - 1u || strncasecmp(text, dir, sizeof dir - 1u) != 0) {
            snprintf(why, why_max, "a user name with another directory than PACK-ONE before it");
            return -1;
        }
        text += sizeof dir - 1u;
        len -= sizeof dir - 1u;
    }
    /* COMPS (041552, mon_sintran_comps), as SINTRAN III compares a user name: a start of the name, and
     * '-' skips to the next '-' of the stored name (D-U fitted DOMAIN-USER, U-T did not fit UTILITY:
     * COPY-FILE on lane 2, nd-lang docs/measurements/short-names-lane2-2026-12-19.md). Both in capitals. */
    char want[128];
    if (len >= sizeof want) {
        snprintf(why, why_max, "a user name this long");
        return -1;
    }
    for (i = 0; i < len; i++) want[i] = (char)toupper((unsigned char)text[i]);
    want[len] = '\0';
    for (i = 0; mon_config_get_user_at(i, at, sizeof at); i++) {
        for (size_t k = 0; at[k]; k++) at[k] = (char)toupper((unsigned char)at[k]);
        const int r = mon_sintran_comps(want, at);
        if (r == 0) continue;
        fits++;
        snprintf(fit, sizeof fit, "%s", at);
        if (r == 2) {
            fits = 1;
            break;
        }
    }
    if (i == 0 && fits == 0) {
        snprintf(why, why_max, "USERS.JSON is not there, not valid, or names no user");
        return -1;
    }
    if (len == 0 || fits > 1) return 045;
    if (fits == 0) return 047;
    if (strcmp(fit, want) != 0 && !shortened) {
        snprintf(why, why_max, "a shortened user name that fits one user");
        return -1;
    }
    /* the whole name of the user found: longer than the text when it was shortened */
    const size_t flen = strlen(fit);
    if (flen >= size) {
        snprintf(why, why_max, "a user name this long");
        return -1;
    }
    for (i = 0; i <= flen; i++)
        name[i] = (fit[i] >= 'a' && fit[i] <= 'z') ? (char)(fit[i] - 'a' + 'A') : fit[i];
    return 0;
}

int mon_user_match(const char* text, size_t len, char* name, size_t size, char* why, size_t why_max) {
    return user_match(text, len, name, size, why, why_max, 0);
}

bool mon_flpar_user_byte(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == ':' ||
           c == '\'';
}

int mon_user_match_shortened(const char* text, size_t len, char* name, size_t size, char* why,
                             size_t why_max) {
    return user_match(text, len, name, size, why, why_max, 1);
}
