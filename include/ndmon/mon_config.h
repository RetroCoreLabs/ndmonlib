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
 * SINTRAN root holds the list in the text file USER-INDEXES.TXT, one user a line:
 *
 *     NAME DIRECTORY-INDEX USER-INDEX
 *
 * numbers in decimal, or in octal with a B after them (13B); a # starts a comment.
 * The file is read on every call (it is small, and it may change between runs).
 *
 * Returns: 1 and both indexes when the list names the user; 0 when the file is not
 * there, does not name the user or has a bad line for it. The caller must then not
 * make up an index.
 */
int mon_config_get_user_index(const char* user, unsigned* dir_index, unsigned* user_index);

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
 */
typedef struct MonDomainInfo {
    char owner[32];
    char name[64];
    uint32_t segment_mask;
    int old_format;
    int known;
} MonDomainInfo;

/** Set the running domain (NULL clears it: no domain known). */
void mon_config_set_domain(const MonDomainInfo* info);

/** Copy the running domain into *info (info->known is 0 when none is set). */
void mon_config_get_domain(MonDomainInfo* info);

/**
 * Reset all configuration to defaults.
 */
void mon_config_reset(void);

#endif /* MON_CONFIG_H */
