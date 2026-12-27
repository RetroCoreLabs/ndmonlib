/*
 * SINTRAN III Configuration Module
 *
 * Stores configuration for SINTRAN file system emulation.
 *
 * Reference: SINTRAN III System Supervisor (ND-830003)
 */

#ifndef MON_CONFIG_H
#define MON_CONFIG_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/**
 * Get SINTRAN root directory.
 *
 * All SINTRAN file operations are relative to this directory.
 * Default: "." (current working directory)
 *
 * Returns: Root directory path (never NULL)
 */
const char* mon_config_get_sintran_root(void);

/**
 * Set SINTRAN root directory.
 *
 * Parameters:
 *   path - Root directory path (NULL resets to default)
 */
void mon_config_set_sintran_root(const char* path);

/**
 * Get current SINTRAN user.
 *
 * Used when filename doesn't specify a user, e.g., "FILE:DATA"
 * maps to "{root}/{current_user}/FILE.DATA"
 *
 * Default: "GUEST"
 *
 * Returns: Current user name (never NULL)
 */
const char* mon_config_get_current_user(void);

/**
 * Set current SINTRAN user.
 *
 * Parameters:
 *   user - User name (NULL resets to default)
 */
void mon_config_set_current_user(const char* user);

/**
 * Look up the directory index and user index of a SINTRAN user.
 *
 * SINTRAN III keeps both in the user's entry in the user file of the directory
 * (byte 36 = directory index, byte 37 = user index; NDInsight
 * SINTRAN/Filesystem/on-disk-format/user-entry.md). The user index is the slot of the
 * entry in the user file: on a pack where ndtool -u lists M8C as [013], 143B
 * ExecutionInfo run by M8C gave 11 under SINTRAN III (nd-lang probe MC31); SYSTEM [000]
 * gave 0 (MC25), LANE2 [011] gave 9 (MC29). The host file tree has no user file, so the
 * SINTRAN root holds the users in the JSON file USERS.JSON (MON_CONFIG_USER_FILE),
 * read with cJSON (external/cJSON):
 *
 *     {
 *       "comment": "any text; not read",
 *       "users": [
 *         { "name": "SYSTEM", "directory_index": 0, "user_index": 0 },
 *         { "name": "GUEST",  "directory_index": 0, "user_index": 9 }
 *       ]
 *     }
 *
 * One object a user. The field names are the ones of the user entry (user-entry.md:
 * byte 36 directory index, byte 37 user index); numbers are JSON numbers, so decimal
 * (11B is 9). The name is matched without regard to case; the first entry with the
 * name counts. Other keys, at the top or in a user, are not read here ("object_indexes"
 * is read by mon_config_get_object_index): room for more of the
 * user entry later (friends, default access), added when a
 * monitor call needs them and their values are measured. docs/users-json.md.
 * The file is read on every call (it is small, and it may change between runs).
 *
 * Returns: 1 and both indexes when the file names the user; 0 when the file is not
 * there, is not valid JSON, does not name the user, or the user's entry has no whole
 * number from 0 to 255 for either index. The caller must then not make up an index.
 */
#define MON_CONFIG_USER_FILE "USERS.JSON"
int mon_config_get_user_index(const char* user, unsigned* dir_index, unsigned* user_index);

/**
 * The object index of a file of a user: the slot of the file's object entry in the
 * user's object file, which 217B GetAllFileIndexes gives (with the user's directory and
 * user index).
 *
 * The host tree has no object file, so the number is handed out when the file is made
 * through ndmonlib (the file layer calls this right after the create; lane 2 numbers its
 * files the same way, docs/users-json.md), or else the first time it is asked for: the
 * lowest number from 0 that no other file of the user holds, stored in
 * USERS.JSON under the user as "object_indexes": { "NAME:TYPE": number }. Then the file
 * keeps its number across runs. The numbers do not match the slots of a real disk (an
 * emulator choice, docs/users-json.md). USERS.JSON is written in one step (a temporary
 * file, then rename); every other key is kept.
 *
 *   user      - the user that owns the file (the folder it lies in)
 *   name_type - "NAME:TYPE" (matched in capitals)
 *
 * Returns: 1 and the three numbers; 0 when USERS.JSON is not there, is not valid JSON,
 * does not name the user, has a bad index for the user, has an "object_indexes" that is
 * not an object of whole numbers 0 to 65535, or could not be written. Nothing is written
 * then, so a broken file is never replaced.
 */
int mon_config_get_object_index(const char* user, const char* name_type,
                                unsigned* dir_index, unsigned* user_index,
                                unsigned* object_index);

/**
 * Takes a deleted file's object index out of USERS.JSON, so the number is free for the
 * next new file of the user. SINTRAN III reuses a deleted file's FILE number and renumbers
 * no other file (lane 2, sintranx src/docs/measurements-command-class-and-case.md section 4).
 * Returns 1 when there was nothing to take out or it was taken out; 0 when the file
 * could not be written.
 */
int mon_config_forget_object_index(const char* user, const char* name_type);

/** A renamed file keeps its object index. Returns as mon_config_forget_object_index. */
int mon_config_rename_object_index(const char* user, const char* name_type, const char* new_name_type);

/** One "NAME:TYPE" (as stored, in capitals) and its object index, for mon_config_object_index_table. */
typedef void (*MonObjectIndexFn)(void* arg, const char* name_type, unsigned object_index);

/**
 * Every object index the user holds in USERS.JSON, read in ONE reading of the file: fn is called once
 * per file. Nothing is handed out or written. Returns 1 (also when the user has no list yet), or 0 when
 * the file, the user or its list is not good (the cases where mon_config_get_object_index answers 0);
 * fn is not called then.
 */
int mon_config_object_index_table(const char* user, MonObjectIndexFn fn, void* arg);

/** How many times USERS.JSON has been read since the program started (for tests that count the
 *  work a monitor call does, not its time). */
unsigned long mon_config_user_file_loads(void);

/** True when the user's entry says 0 pages reserved. */
bool mon_config_user_has_no_pages(const char* user);

/**
 * CREATE-USER: a new entry in USERS.JSON (name in capitals, checked by the caller) with the lowest
 * free slot, 0 pages, the default access word CREATE-USER gave on lane 2 (public none, friend and own
 * RWACD), and the host folder. 0; 051B USER ALREADY EXISTS; -1 with why.
 */
int mon_config_create_user(const char* name, char* why, size_t why_max);

/**
 * The unreserved pages of the directory (PACK-ONE, the directory USERS.JSON is the user file of):
 * the pool GIVE-USER-SPACE takes from and TAKE-USER-SPACE and DELETE-USER give back to (lane 2,
 * docs/measurements/user-commands-and-mode-crlf-2026-12-03.md sections 3 and 4). The host tree has
 * no directory entry, so the count is a top-level key of USERS.JSON:
 *
 *   "ndfs.directory_pages_unreserved": a whole number 0 to 2147483647
 *
 * The name follows the ndfs.* keys of the user entry; RetroIO has no key for this field (BUGS.md
 * M60). Get: 1 and the count; 0 when USERS.JSON or the key is not there or the value is not a whole
 * number in the range. Set: 1 when written, 0 when not.
 */
#define MON_CONFIG_UNRESERVED_KEY "ndfs.directory_pages_unreserved"
int mon_config_get_unreserved_pages(int64_t* pages);
int mon_config_set_unreserved_pages(int64_t pages);

/**
 * Object blocks: each holds the object entries of 256 files; a user starts with one and SYSTEM may give
 * it up to 15 more with GIVE-OBJECT-BLOCKS (16 at most, 4096 files: ND-60.128.5 p. 152). Measured on lane 2
 * (nd-lang docs/measurements/user-file-limit-2026-12-18.md): the 257th file of a user with one block gave
 * 077B ATTEMPT TO CREATE TOO MANY FILES; after GIVE-OBJECT-BLOCKS user,1 the limit was 512 and the next
 * file took object index 400B (block 1, entry 0). The count is the user's "ndfs.object_blocks" in
 * USERS.JSON; a user without it has 1, as CREATE-USER gives (SYSTEM and RONNY on the base pack: 1).
 */
#define MON_CONFIG_OBJECT_BLOCKS_KEY "ndfs.object_blocks"
#define MON_CONFIG_OBJECT_BLOCK_FILES 256u
#define MON_CONFIG_OBJECT_BLOCKS_MAX 16u
/** The user's object blocks: 1 and the count (1 to 16), 0 for no such user or a count that is not 1 to 16. */
int mon_config_get_object_blocks(const char* user, unsigned* blocks);
/** The user's object blocks grow by n (the caller has checked 1 to 16 after). 0 when written; -1 with why. */
int mon_config_give_object_blocks(const char* user, unsigned n, char* why, size_t why_max);

/** A user's reserved pages ("ndfs.pages_reserved"): 1 and the count, 0 when not known. */
int mon_config_get_pages_reserved(const char* user, int64_t* pages);

/**
 * A user's pages reserved and pages used, read from USERS.JSON without writing it (the keys
 * "ndfs.pages_reserved" and "ndfs.pages_used", user entry bytes 28-31 and 32-35; see
 * mon_config_change_pages_used for their form). For a tool that only shows them.
 *
 * Returns MON_USER_PAGES_KNOWN (1) with both counts; MON_USER_PAGES_NOT_KNOWN (0) when
 * USERS.JSON, the user or either key is not there, or a value is not a whole number from 0 to
 * 2147483647. Then nothing is written to `reserved` or `used`, and the caller shows the counts as
 * not known, never as 0.
 */
#define MON_USER_PAGES_KNOWN     1
#define MON_USER_PAGES_NOT_KNOWN 0
int mon_config_get_user_pages(const char* user, int64_t* reserved, int64_t* used);

/**
 * GIVE-USER-SPACE (pages > 0 or 0) and TAKE-USER-SPACE (pages < 0): the user's reserved pages
 * grow by `pages` and the directory's unreserved pages shrink by the same, in one write. The caller
 * has checked the rules (two pages left, not more than reserved minus used). 0 when written; -1
 * with why when a count is not known or the file could not be written.
 */
int mon_config_move_user_space(const char* user, int64_t pages, char* why, size_t why_max);

/**
 * DELETE-USER: the user's entry goes from USERS.JSON, its reserved pages go back to the
 * directory's unreserved pages, its host folder (empty, checked by the caller) is removed. The slot
 * is free again. 0; -1 with why (reserved pages and no unreserved count, a write that failed).
 */
int mon_config_delete_user(const char* name, char* why, size_t why_max);

/**
 * A user's default file access and friends, from the user's object in USERS.JSON, under the
 * key names RetroIO gives the same user-entry fields (RetroIO NdfsPropertyBagKeys:
 * DefaultFileAccess, Friends):
 *
 *   "ndfs.default_file_access": a JSON number, the access word every new file of the user
 *       gets (user entry bytes 40-41): own tier bits 0-4, friend 5-9, public 10-14, in each
 *       R=1 W=2 A=4 C=8 D=16. Not there: the system default (mon_file_rights.h).
 *   "ndfs.friends": text "NAME=LETTERS,NAME=LETTERS", e.g. "GUEST=RWA,OPER=R" (user entry
 *       bytes 48-63, friends by name; RetroIO keeps the original numbers apart in
 *       "ndfs.friends_original", not read here).
 *
 * Returns 1 and the value; 0 when USERS.JSON, the user or the key is not there; -1 when the
 * key is there with a value of the wrong form (a number outside 0..32767, text that does not
 * fit), which the caller must report, never take as "no key".
 */
#define MON_CONFIG_DEFAULT_ACCESS_KEY "ndfs.default_file_access"
#define MON_CONFIG_FRIENDS_KEY        "ndfs.friends"
int mon_config_get_default_file_access(const char* user, unsigned* word);
int mon_config_get_friends(const char* user, char* text, size_t size);

/**
 * @brief Set a user's default file access word ("ndfs.default_file_access" in USERS.JSON), as
 *        SET-DEFAULT-FILE-ACCESS does: SINTRAN keeps it with the user (lane 2: it lasted over a
 *        log-out and a cold boot).
 * @param user     the user's whole name
 * @param word     own tier bits 0-4, friend 5-9, public 10-14 (at most 077777B)
 * @param why      the reason on failure
 * @param why_max  the size of why
 * @return 0, or -1 with why set (no such user, USERS.JSON not written)
 */
int mon_config_set_default_file_access(const char *user, unsigned word, char *why, size_t why_max);

/**
 * The eight friend slots of a user (user entry bytes 48-63), as CREATE-FRIEND, DELETE-FRIEND,
 * SET-FRIEND-ACCESS and LIST-FRIENDS use them. "ndfs.friends" holds the slots in order: an item
 * "NAME=LETTERS" is a slot in use, an EMPTY item a free slot ("RONNY=R,,UTILITY=R": slot 1 free).
 * SINTRAN III keeps a deleted friend's slot free and gives it to the next CREATE-FRIEND, and
 * LIST-FRIENDS prints the slot number (lane 2, nd-lang docs/measurements/friends-2026-12-09.md
 * section 4), so the free slots are kept. RetroIO and the file rights pass empty items over.
 * Free slots after the last used one are not written; a list with no friend removes the key.
 *
 * Read: 0 and the slots; -1 with why for a key of the wrong form or more than eight items.
 * Write: 0; -1 with why (no USERS.JSON, no such user, a write that failed).
 */
#define MON_FRIEND_SLOTS 8
typedef struct MonFriendSlot {
    bool used;
    char name[24];  /* the friend's user name as USERS.JSON spells it */
    unsigned bits;  /* R=1 W=2 A=4 C=8 D=16 */
} MonFriendSlot;
int mon_config_read_friend_slots(const char* user, MonFriendSlot slots[MON_FRIEND_SLOTS], char* why,
                                 size_t why_max);
int mon_config_write_friend_slots(const char* user, const MonFriendSlot slots[MON_FRIEND_SLOTS], char* why,
                                  size_t why_max);


/**
 * Changes the pages a user occupies, as SINTRAN III's CUSED (006-S3FS 55206B, NDInsight
 * SINTRAN/Filesystem/code-logic/allocation.md section 8) does: used + pages is the new
 * count; when reserved minus that is below 0 (32-bit, signed) the change is refused with
 * 075B and nothing is written, else the new count is stored. A negative `pages` gives pages
 * back (CreateFile does so when the pack has no room after the charge, 116044B).
 *
 * The values are the user entry's (bytes 28-31 and 32-35), kept in USERS.JSON under the
 * key names RetroIO gives the same fields (NdfsPropertyBagKeys PagesReserved, PagesUsed):
 *
 *   "ndfs.pages_reserved": the quota, a whole number 0 to 2147483647
 *   "ndfs.pages_used":     the pages occupied, the same range
 *
 * Returns MON_PAGES_CHANGED (1) when stored; MON_PAGES_OVER (0) when refused (075B);
 * MON_PAGES_NOT_KNOWN (-1) when USERS.JSON, the user or either key is not there, a value is
 * not a whole number in the range, or the file could not be written. The caller must then
 * stop by name, never take a quota it does not know.
 */
#define MON_CONFIG_PAGES_RESERVED_KEY "ndfs.pages_reserved"
#define MON_CONFIG_PAGES_USED_KEY     "ndfs.pages_used"
#define MON_PAGES_CHANGED   1
#define MON_PAGES_OVER      0
#define MON_PAGES_NOT_KNOWN (-1)
int mon_config_change_pages_used(const char* user, int32_t pages);

/**
 * The name of a user from its directory index and user index: the other way round from
 * mon_config_get_user_index, over the same USERS.JSON entries, for 214B GetUserName.
 * The first entry with both indexes counts. The name is copied as the file spells it.
 *
 * Returns:
 *   MON_USER_NAME_FOUND   (1) the name is in `name`;
 *   MON_USER_NAME_NO_DIR  (2) no entry has the directory index;
 *   MON_USER_NAME_NO_USER (3) entries have the directory index, none the user index;
 *   0 when USERS.JSON is not there or is not valid JSON, or the name does not fit `size`.
 *     The caller must then not make up a name.
 */
#define MON_USER_NAME_FOUND   1
#define MON_USER_NAME_NO_DIR  2
#define MON_USER_NAME_NO_USER 3
int mon_config_get_user_name(unsigned dir_index, unsigned user_index, char* name, size_t size);

/**
 * The name of the user at index (from 0) of the USERS.JSON "users" list, entries without a
 * text name skipped, as the file spells it. For LIST-FILES (USER) with a shortened user name,
 * which looks at every user. Returns 1, or 0 past the end, when USERS.JSON is not there or not
 * valid JSON, or the name does not fit size.
 */
int mon_config_get_user_at(size_t index, char* name, size_t size);

/**
 * The user a typed name stands for, as SINTRAN III answered 44B (probe MONUS) and CLEAR-PASSWORD on lane 2 (nd-lang
 * docs/measurements/sessions-2026-12-02.md): 0 and its name in capitals; 045B AMBIGUOUS USER NAME (the
 * name is the start of several, or empty); 047B NO SUCH USER NAME IN MAIN DIRECTORY; -1 with why for
 * what was not measured (the start of one user's name only; another directory than PACK-ONE before a
 * colon) or no USERS.JSON. Lower case is taken as capitals. A whole name that is also the start of a
 * longer one is that user: inference. `text` is `len` characters.
 */
int mon_user_match(const char* text, size_t len, char* name, size_t size, char* why, size_t why_max);

/** As mon_user_match, and a name that is the start of one user only is that user, as SINTRAN III
 * answered 213B GetDirUserIndexes on lane 2 (nd-lang probe MONFH: RON gave RONNY, UTIL gave UTILITY;
 * docs/measurements/moncall-256b-nd100-2026-12-09.md section 5). */
int mon_user_match_shortened(const char* text, size_t len, char* name, size_t size, char* why,
                             size_t why_max);

/** Whether SINTRAN III's FLPAR (L07 006-S3FS 046231B) lets the byte c through in a user name (kind U, A 043334B "SU"):
 * letters (lower case too, as measured), digits, "-", "'" and ":". Every other byte FLPAR's loop (046466B-046471B)
 * sends to 046616B -> 047031B, error 021B ILLEGAL CHARACTER IN PARAMETER. Callers that make this FLPAR call: 213B
 * MUIDI (105102B-105104B) and 241B SUSCN (106416B-106420B). */
bool mon_flpar_user_byte(char c);

/**
 * A number that goes up by one each time the front end sets a running domain
 * (mon_config_set_domain with a known domain). A handler that must tell the first call
 * of a program from a later one keeps the number it saw last (214B GetUserName).
 * Setting the caller's domain back after a nested run also counts as a new run.
 */
unsigned mon_config_get_run_number(void);

/**
 * Get automatic scratch file 64 setting.
 *
 * When enabled, scratch file 64 is automatically opened
 * when the MON subsystem initializes.
 *
 * Default: 1 (enabled)
 *
 * Returns: 1 if enabled, 0 if disabled
 */
int mon_config_get_auto_scratch_64(void);

/**
 * Set the ND-100 machine SINTRAN runs on, for the answers that depend on it (262B GetSystemInfo bytes 2 to 5).
 *
 * Parameters:
 *   cpu - 100 (ND-100/CX), 110 (ND-110/CX) or 120 (ND-120/CX)
 *   fpu - the floating point, 32 or 48 bits
 *   why, why_max - the reason, naming the value, when it is refused
 *
 * Default: 100 and 48 (the lane-2 machine). The host sets it once, before programs run; sintranx from
 * SINTRANX/settings/ND100.json, the same values it gives the nd100x machine.
 *
 * Returns: 0, or -1 for a value outside the lists (nothing changed)
 */
int mon_config_set_nd100_machine(int cpu, int fpu, char* why, size_t why_max);

/** The machine mon_config_set_nd100_machine set (either pointer may be NULL). */
void mon_config_get_nd100_machine(int* cpu, int* fpu);

/**
 * Set the ND-500 machine SINTRAN runs, for MON 60B's answers about it (23B read control store, 170B CPU type and
 * microprogram version). Only the model and the microprogram number are kept: the control store is answered as if
 * that microprogram were loaded, giving the number in the one word programs read (Ronny 2026-12-18, BUGS M167).
 *
 * Parameters:
 *   model - the ND-5000 model: 5200, 5400, 5500, 5700, 5800, 5830 or 5850 (ND-05.017.01, ND-895061)
 *   micro - the microprogram number, 1 to 16383 (SYSTEM CONFIGURATION A00 masks it to 14 bits)
 *   why, why_max - the reason, naming the value, when it is refused
 *
 * Default: 5800 and 11930, the lane-2 machine (its 170B answer). sintranx from SINTRANX/settings/ND500.json.
 *
 * Returns: 0, or -1 for a value outside the lists (nothing changed)
 */
int mon_config_set_nd500_machine(int model, unsigned micro, char* why, size_t why_max);

/** The machine mon_config_set_nd500_machine set (either pointer may be NULL). */
void mon_config_get_nd500_machine(int* model, unsigned* micro);

/**
 * Set automatic scratch file 64 setting.
 *
 * Parameters:
 *   enabled - 1 to enable, 0 to disable
 */
void mon_config_set_auto_scratch_64(int enabled);

/**
 * The ND-500 domain the front end has placed and is running, as 421B GetActiveSegment
 * names its segments. The front end (nd500x) sets it when it places a domain and puts the
 * caller's back after a nested run.
 *
 *   owner        - the user whose directory the domain file was found in
 *   name         - the domain file's name without its type (G421 for G421:DOM)
 *   segment_mask - bit s set when segment s (0 to 31) of the domain is used
 *   old_format   - 1 for a :PSEG/:DSEG domain of DESCRIPTION-FILE:DESC, 0 for a :DOM
 *   known        - 0 when no domain is set (the fields are then empty)
 *   segment_name  - old_format only: the name of the domain's segment entry in the DESC,
 *                   without its (directory:user) part (SEGMENT-D002-S01, COBOL-85-K01)
 *   segment_owner - old_format only: the user whose directory holds the segment files
 */
typedef struct MonDomainInfo {
    char owner[32];
    char name[64];
    uint32_t segment_mask;
    int old_format;
    int known;
    char segment_name[64];
    char segment_owner[32];
} MonDomainInfo;

/** Set the running domain (NULL clears it: no domain known). */
void mon_config_set_domain(const MonDomainInfo* info);

/** Copy the running domain into *info (info->known is 0 when none is set). */
void mon_config_get_domain(MonDomainInfo* info);

/**
 * The 64-byte user entry of `user` as MON 44B GetUserEntry gives it, built from USERS.JSON
 * (docs/users-json.md, "The user entry"). Measured on lane 2 (nd-lang docs/measurements/
 * user-entry-enter-count-2026-12-07.md and sessions-2026-12-02.md section 4):
 *
 *   0      201B (used, a user entry)       1      ndfs.enter_count
 *   2-17   the name in capitals, 047B, 0   18-19  ndfs.password (0 when there is none)
 *   20-23  ndfs.user_date_created          24-27  ndfs.last_entered
 *   28-31  ndfs.pages_reserved             32-35  ndfs.pages_used
 *   36     directory_index                 37     user_index
 *   38-39  0                               40-41  ndfs.default_file_access
 *   42-45  user_index, twice               46-47  0
 *   48-63  ndfs.friends: eight words, bit 15 in use, bits 12-8 D C A W R, bits 7-0 user index
 *
 * Returns 0 and the entry; -1 with why naming the key when a value is not there or has the
 * wrong form, or the name has 16 characters or more (not measured). The caller stops by name.
 */
#define MON_CONFIG_ENTER_COUNT_KEY  "ndfs.enter_count"
#define MON_CONFIG_DATE_CREATED_KEY "ndfs.user_date_created"
#define MON_CONFIG_LAST_ENTERED_KEY "ndfs.last_entered"
int mon_config_user_entry(const char* user, uint8_t entry[64], char* why, size_t why_max);

/**
 * A log-in (step +1) or a log-out (step -1) of `user`, as SINTRAN III keeps it in the user entry:
 * the log-in adds 1 to byte 1 (ndfs.enter_count) and writes the clock's time into bytes 24-27
 * (ndfs.last_entered); the LOGOUT takes the 1 off. A count that is not there or not 0 to 255 is
 * left as it is (44B then stops by name); 255 at a log-in and 0 at a log-out are left as they are
 * (not measured, BUGS.md M81). Step +2 adds the 1 and leaves the time: 242B OldUser giving the
 * enter back to the user logged in (lane B, probe ENTA on lane 2, 2026-12-23: SYSTEM's bytes 24-27
 * the same before 241B and after 242B). Returns 1 when USERS.JSON was written.
 */
int mon_config_user_entered(const char* user, int step);

/**
 * SINTRAN III's start: every user's enter count (byte 1 of the user entry, ndfs.enter_count) set to 0, for the host
 * to call once when the system starts, before anything logs in. Measured on lane 2 (the silent lane, 2026-12-24):
 * the boot loop at 062114B-062116B, level 1, stores each entry's first word back with byte 1 cleared (100400B for
 * byte 0 201B); SYSTEM's and RT's count of 1 on the pack went to 0, then the start's own log-ins made them 1. The
 * last-entered time is left. A count that is not there, or not a number, is left as it is (44B then stops by name).
 * Returns 1 when USERS.JSON was written, 0 when there is no file or it could not be written.
 */
int mon_config_users_clear_enter_counts(void);

/**
 * Reset all configuration to defaults.
 */
void mon_config_reset(void);

#endif /* MON_CONFIG_H */
