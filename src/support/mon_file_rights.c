/*
 * mon_file_rights.c - SINTRAN III file access words and the open check. See
 * include/ndmon/mon_file_rights.h.
 *
 * Every answer below was measured on lane 2 (SINTRAN III VSX/500 L on nd100x with its emulated
 * ND-5000, user LANE2, nd-lang probes tools/image/nd500-probes/G50R.PLNC and G50S.PLNC,
 * nd-lang docs/measurements/file-access-2026-12-01.md) unless marked as inference.
 */
#include "ndmon/mon_file_rights.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h> /* strcasecmp */
#ifdef _WIN32
#define strcasecmp _stricmp
#endif

#include "ndmon/mon_config.h"
#include "ndmon/mon_path.h"
#include "ndmon/mon_xat.h"
#include "ndmon/mon_file_table.h"

int mon_rights_letters(const char *text, unsigned *bits)
{
    unsigned b = 0;
    /* An empty text leaves the tier as it was: own RW, public N and friend R each stayed so
     * when 237B got '' for that tier (nd-lang probe G50U, read back with ndtool --stat; G50S
     * case 23 gave a normal return). */
    if (!text || !text[0]) return MON_RIGHTS_UNCHANGED;
    for (const char *p = text; *p; p++) {
        /* lower case is taken as upper case (G50S case 18: "rwacd", then a read open worked) */
        switch (toupper((unsigned char)*p)) {
        case 'R': b |= MON_RIGHT_R; break;
        case 'W': b |= MON_RIGHT_W; break;
        case 'A': b |= MON_RIGHT_A; break;
        case 'C': b |= MON_RIGHT_C; break;
        case 'D': b |= MON_RIGHT_D; break;
        /* "NR" gave own READ (G50S case 24, the access read back with ndtool --stat): N adds
         * nothing. "N" alone gave NONE (G50S cases 1 to 17, public and friend). */
        case 'N': break;
        /* "X" gave 021B (G50R case 10). That every other character does is inference. */
        default: return 17;
        }
    }
    *bits = b;
    return 0;
}

/* The access word of a user's new file: the user's default from USERS.JSON, else the system
 * default. 0, or -1 with why set. */
static int default_for(const char *user, unsigned *word, char *why, size_t why_max)
{
    unsigned w;
    int rc = mon_config_get_default_file_access(user, &w);
    if (rc < 0) {
        snprintf(why, why_max, "USERS.JSON: %s of user %s is not a whole number 0 to 32767",
                 MON_CONFIG_DEFAULT_ACCESS_KEY, user);
        return -1;
    }
    *word = rc > 0 ? w : MON_RIGHTS_SYSTEM_DEFAULT;
    return 0;
}

int mon_rights_of_file(const char *host_path, unsigned *word, char *owner, size_t owner_max,
                       char *why, size_t why_max)
{
    long v = 0;
    int rc;
    if (mon_path_owner(host_path, owner, owner_max) == 0) {
        snprintf(why, why_max, "%s lies in no user folder", host_path);
        return -1;
    }
    rc = mon_xat_get_number(host_path, MON_XAT_RIGHTS_KEY, &v, why, why_max);
    if (rc == 0) rc = mon_xat_get_number(host_path, MON_XAT_NDFS_ACCESS_KEY, &v, why, why_max);
    if (rc < 0) return -1;
    if (rc > 0) {
        if (v < 0 || v > 0xFFFF) {
            snprintf(why, why_max, "%s.xat: the access word %ld is not 0 to 65535", host_path, v);
            return -1;
        }
        *word = (unsigned)v & 0x7FFFu; /* bit 15: RetroIO's lock, not SINTRAN's */
        return 0;
    }
    return default_for(owner, word, why, why_max);
}

/* The letters user has on owner's friend list (USERS.JSON "ndfs.friends", "NAME=LETTERS,...").
 * 1 and the bits when user is a friend, 0 when not, -1 with why set when the list is bad. */
static int friend_mask(const char *owner, const char *user, unsigned *mask, char *why,
                       size_t why_max)
{
    char list[512];
    int rc = mon_config_get_friends(owner, list, sizeof list);
    if (rc < 0) {
        snprintf(why, why_max, "USERS.JSON: %s of user %s is not text", MON_CONFIG_FRIENDS_KEY, owner);
        return -1;
    }
    if (rc == 0) return 0;
    for (char *item = strtok(list, ","); item; item = strtok(NULL, ",")) {
        char *eq = strchr(item, '=');
        while (*item == ' ') item++;
        if (!eq) {
            snprintf(why, why_max, "USERS.JSON: %s of user %s: '%s' has no '='",
                     MON_CONFIG_FRIENDS_KEY, owner, item);
            return -1;
        }
        *eq = '\0';
        char *end = eq;
        while (end > item && end[-1] == ' ') *--end = '\0';
        if (strcasecmp(item, user) != 0) continue;
        if (mon_rights_letters(eq + 1, mask) != 0) {
            snprintf(why, why_max, "USERS.JSON: %s of user %s: the letters of %s are not R W A C D N",
                     MON_CONFIG_FRIENDS_KEY, owner, item);
            return -1;
        }
        return 1;
    }
    return 0;
}

int mon_rights_for_user(const char *host_path, const char *user, unsigned *tier, char *why,
                        size_t why_max)
{
    unsigned word, mask;
    char owner[64];
    if (mon_rights_of_file(host_path, &word, owner, sizeof owner, why, why_max) != 0) return -1;
    /* The owner gets the own tier and nothing else: with own D and public R, or own D and
     * friend R, a read open was refused with 111B (G50S cases 15 and 17). */
    if (user && strcasecmp(owner, user) == 0) {
        *tier = word & 0x1Fu;
        return 0;
    }
    /* A friend gets the friend tier ANDed with the friend's own letters, and that replaces the
     * public tier even when smaller (ND-60.128.5 @CREATE-FRIEND rule 4, @SET-FRIEND-ACCESS
     * rule 2). Measured on lane 2 (nd-lang docs/measurements/friends-2026-12-09.md section 5):
     * RONNY on LANE2's file with friend tier RW: friend R read and not write, friend W write and
     * not read, friend N with public R NOT READ ACCESS; no longer a friend, public R again. */
    int f = friend_mask(owner, user ? user : "", &mask, why, why_max);
    if (f < 0) return -1;
    if (f > 0) {
        *tier = (word >> 5) & mask & 0x1Fu;
        return 0;
    }
    /* Everybody else: public. LANE2 on a SYSTEM file with public READ: read open worked, write
     * open gave 106B (G50S cases 21 and 22). */
    *tier = (word >> 10) & 0x1Fu;
    return 0;
}

int mon_rights_set(const char *host_path, unsigned word, char *why, size_t why_max)
{
    return mon_xat_set_number(host_path, MON_XAT_RIGHTS_KEY, (long)(word & 0x7FFFu), why, why_max);
}

int mon_rights_new_file(const char *host_path, const char *user, char *why, size_t why_max)
{
    unsigned word;
    if (default_for(user, &word, why, why_max) != 0) return -1;
    if (mon_rights_set(host_path, word, why, why_max) != 0) return -1;
    return mon_xat_set_string(host_path, MON_XAT_RIGHTS_OWNER_KEY, user, why, why_max);
}

int mon_rights_open_error(unsigned access_code, unsigned tier)
{
    const unsigned r = tier & MON_RIGHT_R, w = tier & MON_RIGHT_W, a = tier & MON_RIGHT_A;
    switch (access_code) {
    case 1: /* sequential read */
    case 3: /* random read */
        /* own R: 1 and 3 opened (G50R cases 3, 6); own D, own WAD: 1 gave 111B (G50R 12, 14).
         * That 3 gives 111B too is inference from 1. */
        return r ? 0 : 0111;
    case 0: /* sequential write */
        /* own R: 106B (G50R 2); own AD: 106B (G50S 6); own WAD: opened (G50R 16). That W
         * alone is enough is inference: W without A was not opened with 0. */
        return w ? 0 : 0106;
    case 5: /* sequential write append */
        /* own R, WD and AD: 110B (G50R 4, G50S 2 and 7); own WAD: opened (G50R 15). So both W
         * and A, as the text NOT WRITE AND APPEND ACCESS says. */
        return (w && a) ? 0 : 0110;
    case 2: /* random read or write */
    case 4: /* sequential read or write */
        /* 2 with own R, WD, AD: 113B; with RWD opened (G50R 5, G50S 3, 8, 12). 4 with WD, RD:
         * 113B; RWD opened (G50S 4, 10, 13). */
        return (r && w) ? 0 : 0113;
    default:
        /* 6 to 11 were not measured against the access word. With R, W, A and C all in the
         * tier no refusal is left that the letters could give: inference. */
        if ((tier & (MON_RIGHT_R | MON_RIGHT_W | MON_RIGHT_A | MON_RIGHT_C)) ==
            (MON_RIGHT_R | MON_RIGHT_W | MON_RIGHT_A | MON_RIGHT_C))
            return 0;
        return MON_RIGHTS_NOT_MEASURED;
    }
}

int mon_file_set_access_letters(const char* spec, const char* const letters[3], char* why,
                                size_t why_max)
{
    unsigned bits[3];
    unsigned keep = 0;
    /* The letters first: whether SINTRAN looks at the file or the letters first was not measured
     * (021B came on a file that is there, 056B with good letters; 237B G50R, and SET-FILE-ACCESS
     * at the @ prompt and through 70B the same, nd-lang docs/measurements/
     * set-file-access-2026-12-09.md). Inference. */
    for (int i = 0; i < 3; i++) {
        const int r = mon_rights_letters(letters[i], &bits[i]);
        if (r == MON_RIGHTS_UNCHANGED) {
            bits[i] = 0;
            keep |= MON_RIGHTS_WORD(i == 0 ? 0x1Fu : 0u, i == 1 ? 0x1Fu : 0u, i == 2 ? 0x1Fu : 0u);
            continue;
        }
        if (r != 0) return r; /* 021B ILLEGAL CHARACTER IN PARAMETER (G50R case 10, SFA1 X) */
    }
    return mon_file_set_access(spec, MON_RIGHTS_WORD(bits[0], bits[1], bits[2]), keep, why, why_max);
}
