/*
 * mon_parity.c - even parity in bit 7 of text bytes. See include/ndmon/mon_parity.h.
 *
 * The one copy of the converter: the ndparity program (tools/ndparity/ndparity.c) and the
 * SHELL-PARITY command of the nd100x and nd500x shells call it.
 */
#include "ndmon/mon_parity.h"
#include "mon_host_files.h" /* the host's file entry */
#include "ndmon/mon_config.h"
#include "ndmon/mon_path.h"
#include "ndmon/mon_xat.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

uint8_t mon_parity_even_byte(uint8_t b)
{
    uint8_t low = (uint8_t)(b & 0x7Fu);
    unsigned ones = 0;
    for (uint8_t v = low; v != 0; v = (uint8_t)(v >> 1)) {
        ones += v & 1u;
    }
    return (ones & 1u) ? (uint8_t)(low | 0x80u) : low;
}

size_t mon_parity_add_buf(uint8_t *buf, size_t n)
{
    size_t changed = 0;
    for (size_t i = 0; i < n; i++) {
        uint8_t e = mon_parity_even_byte(buf[i]);
        if (e != buf[i]) {
            buf[i] = e;
            changed++;
        }
    }
    return changed;
}

size_t mon_parity_strip_buf(uint8_t *buf, size_t n)
{
    size_t changed = 0;
    for (size_t i = 0; i < n; i++) {
        if (buf[i] & 0x80u) {
            buf[i] = (uint8_t)(buf[i] & 0x7Fu);
            changed++;
        }
    }
    return changed;
}

MonParityKind mon_parity_check_buf(const uint8_t *buf, size_t n, MonParityCount *count)
{
    MonParityCount c = {n, 0, 0};
    for (size_t i = 0; i < n; i++) {
        if (buf[i] & 0x80u) c.bit7_set++;
        if (mon_parity_even_byte(buf[i]) != buf[i]) c.odd++;
    }
    if (count) *count = c;
    if (n == 0) return MON_PARITY_EMPTY;
    if (c.bit7_set == 0 && c.odd == 0) return MON_PARITY_BOTH;
    if (c.bit7_set == 0) return MON_PARITY_PLAIN;
    if (c.odd == 0) return MON_PARITY_EVEN;
    return MON_PARITY_MIXED;
}

const char *mon_parity_kind_text(MonParityKind kind)
{
    switch (kind) {
    case MON_PARITY_EMPTY: return "empty";
    case MON_PARITY_PLAIN: return "plain (bit 7 clear in every byte)";
    case MON_PARITY_EVEN:  return "even parity in every byte";
    case MON_PARITY_BOTH:  return "plain and even parity both (add and strip leave it unchanged)";
    case MON_PARITY_MIXED: return "mixed (binary, or text with and without parity)";
    }
    return "?";
}

int mon_parity_action_from_word(const char *word, MonParityAction *action)
{
    static const struct {
        const char *word;
        MonParityAction action;
    } WORDS[] = {
        {"ADD", MON_PARITY_ADD},         {"STRIP", MON_PARITY_STRIP},
        {"CHECK", MON_PARITY_CHECK},     {"COPY-IN", MON_PARITY_COPY_IN},
        {"COPY-OUT", MON_PARITY_COPY_OUT}, {"FLAG", MON_PARITY_FLAG},
        {"UNFLAG", MON_PARITY_UNFLAG},
    };
    if (!word) return -1;
    char up[16];
    size_t i = 0;
    for (; word[i] && i < sizeof up - 1; i++) up[i] = (char)toupper((unsigned char)word[i]);
    if (word[i]) return -1;
    up[i] = 0;
    for (size_t k = 0; k < sizeof WORDS / sizeof WORDS[0]; k++) {
        if (strcmp(up, WORDS[k].word) == 0) {
            *action = WORDS[k].action;
            return 0;
        }
    }
    return -1;
}

/* The whole file into a new buffer; 0, or -1 with why set. An empty file gives a 1-byte
 * buffer and *n 0. */
static int read_all(const char *path, uint8_t **buf, size_t *n, char *why, size_t why_max)
{
    MonHostFile *f = NULL;
    if (mon_hf_open(path, "rb", &f) != 0) {
        snprintf(why, why_max, "cannot open %s", path);
        return -1;
    }
    size_t cap = 4096, len = 0;
    int bad = 0;
    uint8_t *b = malloc(cap);
    while (b) {
        const long got = mon_hf_pread(f, len, b + len, cap - len);
        if (got < 0) {
            bad = 1;
            break;
        }
        len += (size_t)got;
        if (len < cap) break;
        uint8_t *nb = realloc(b, cap * 2);
        if (!nb) {
            free(b);
            b = NULL;
            break;
        }
        b = nb;
        cap *= 2;
    }
    mon_hf_close(f);
    if (!b || bad) {
        free(b);
        snprintf(why, why_max, "cannot read %s", path);
        return -1;
    }
    *buf = b;
    *n = len;
    return 0;
}

static int write_all(const char *path, const uint8_t *buf, size_t n, char *why, size_t why_max)
{
    /* A conversion is no edit on the host (MON_XAT_HOST_WRITTEN_KEY), but an edit made before it
     * and not yet counted stays one. */
    const int unchanged = mon_xat_host_unchanged(path);
    MonHostFile *f = NULL;
    if (mon_hf_open(path, "wb", &f) != 0) {
        snprintf(why, why_max, "cannot write %s", path);
        return -1;
    }
    int bad = n && mon_hf_pwrite(f, 0, buf, n) != (long)n;
    if (mon_hf_close(f) != 0) bad = 1;
    if (bad) {
        snprintf(why, why_max, "cannot write %s", path);
        return -1;
    }
    return unchanged ? mon_xat_host_kept(path, why, why_max) : 0;
}

int mon_parity_unflag_path(const char *path, char *why, size_t why_max)
{
    uint8_t *buf;
    size_t n;
    if (read_all(path, &buf, &n, why, why_max) != 0) return -1;
    MonParityCount c;
    mon_parity_check_buf(buf, n, &c);
    int rc = 0;
    if (c.bit7_set) {
        /* RetroIO FileCopy refuses the same: a flagged host file is 7-bit text, and adding
         * parity over a byte with bit 7 set would lose that bit. */
        snprintf(why, why_max, "%s is flagged %s but %zu bytes have bit 7 set", path,
                 MON_XAT_PARITY_KEY, c.bit7_set);
        rc = -1;
    } else if (mon_parity_add_buf(buf, n) && write_all(path, buf, n, why, why_max) != 0) {
        rc = -1;
    } else if (mon_xat_set_bool(path, MON_XAT_PARITY_KEY, 0, why, why_max) != 0) {
        rc = -1;
    }
    free(buf);
    return rc;
}

int mon_parity_flag_if_even(const char *path, char *why, size_t why_max)
{
    uint8_t *buf;
    size_t n;
    if (read_all(path, &buf, &n, why, why_max) != 0) return -1;
    MonParityCount c;
    mon_parity_check_buf(buf, n, &c);
    int rc = 0;
    if (c.odd == 0) {
        /* every byte even (RetroIO TextParity.IsEvenThroughout; an empty file too) */
        if (mon_parity_strip_buf(buf, n) && write_all(path, buf, n, why, why_max) != 0) {
            rc = -1;
        } else if (mon_xat_set_bool(path, MON_XAT_PARITY_KEY, 1, why, why_max) != 0) {
            rc = -1;
        } else {
            rc = 1;
        }
    }
    free(buf);
    return rc;
}

int mon_parity_sintran_host_path(const char *sintran_name, char *host_path, size_t n, char *why,
                                 size_t why_max)
{
    SintranFileName fn;
    char reason[160] = "";
    int r = mon_check_sintran_name(sintran_name, &fn, reason, sizeof reason);
    if (r == 17) {
        snprintf(why, why_max, "%s: illegal character in the name", sintran_name);
        return -1;
    }
    if (r != 0) {
        snprintf(why, why_max, "%s: %s", sintran_name, reason[0] ? reason : "not a file name");
        return -1;
    }
    if (fn.type[0] == 0) {
        snprintf(why, why_max, "%s: give the file type, e.g. NAME:SYMB", sintran_name);
        return -1;
    }
    char named[SINTRAN_MAX_USER + SINTRAN_MAX_NAME + 4];
    if (fn.user[0]) {
        snprintf(named, sizeof named, "(%s)%s", fn.user, fn.name);
    } else {
        snprintf(named, sizeof named, "%s", fn.name);
    }
    /* mon_translate_path makes the user folder when it is not there. A copy must not make a
     * new user out of a mistyped name, so the folder is looked for first: the root and the
     * user name, as mon_translate_path joins them ('/' works as a separator on Windows too). */
    char user[SINTRAN_MAX_USER + 1];
    if (fn.user[0]) {
        snprintf(user, sizeof user, "%s", fn.user);
    } else {
        snprintf(user, sizeof user, "%s", mon_config_get_current_user());
        for (char *p = user; *p; p++) *p = (char)toupper((unsigned char)*p);
    }
    char folder[1024];
    MonHostStat st;
    snprintf(folder, sizeof folder, "%s/%s", mon_config_get_sintran_root(), user);
    if (mon_hf_stat(folder, &st) != 0 || !st.is_dir) {
        snprintf(why, why_max, "%s: no user folder %s under the SINTRAN root %s", sintran_name,
                 user, mon_config_get_sintran_root());
        return -1;
    }
    if (mon_translate_path(named, fn.type, host_path, n) != 0) {
        snprintf(why, why_max, "%s: the host path is too long", sintran_name);
        return -1;
    }
    return 0;
}

int mon_parity_file(FILE *out, MonParityAction action, const char *path, const char *shown)
{
    char why[1200];
    uint8_t *buf;
    size_t n;
    if (!shown) shown = path;
    if (read_all(path, &buf, &n, why, sizeof why) != 0) {
        fprintf(out, "%s: %s\n", shown, why);
        return 1;
    }
    MonParityCount c;
    MonParityKind kind = mon_parity_check_buf(buf, n, &c);
    int rc = 0;
    int flagged = mon_xat_get_bool(path, MON_XAT_PARITY_KEY, why, sizeof why);
    if (flagged < 0) {
        fprintf(out, "%s: %s\n", shown, why);
        free(buf);
        return 1;
    }
    const char *flag_note = flagged ? "; flagged " MON_XAT_PARITY_KEY " (SINTRAN keeps it with parity)" : "";
    if (action == MON_PARITY_CHECK) {
        if (kind == MON_PARITY_MIXED) {
            fprintf(out, "%s: %s; %zu bytes, %zu with bit 7 set, %zu with odd parity%s\n", shown,
                    mon_parity_kind_text(kind), c.bytes, c.bit7_set, c.odd, flag_note);
        } else {
            fprintf(out, "%s: %s; %zu bytes%s\n", shown, mon_parity_kind_text(kind), c.bytes,
                    flag_note);
        }
    } else if (action == MON_PARITY_FLAG) {
        if (kind == MON_PARITY_MIXED) {
            fprintf(out, "%s: not flagged: %s; %zu with bit 7 set, %zu with odd parity\n", shown,
                    mon_parity_kind_text(kind), c.bit7_set, c.odd);
            rc = 1;
        } else {
            size_t changed = mon_parity_strip_buf(buf, n);
            if ((changed && write_all(path, buf, n, why, sizeof why) != 0) ||
                mon_xat_set_bool(path, MON_XAT_PARITY_KEY, 1, why, sizeof why) != 0) {
                fprintf(out, "%s: %s\n", shown, why);
                rc = 1;
            } else {
                fprintf(out, "%s: flagged %s, %zu of %zu bytes stripped\n", shown,
                        MON_XAT_PARITY_KEY, changed, n);
            }
        }
    } else if (action == MON_PARITY_UNFLAG) {
        if (!flagged) {
            fprintf(out, "%s: not flagged, not changed\n", shown);
        } else if (mon_parity_unflag_path(path, why, sizeof why) != 0) {
            fprintf(out, "%s: %s\n", shown, why);
            rc = 1;
        } else {
            fprintf(out, "%s: %s cleared, parity added to %zu bytes\n", shown,
                    MON_XAT_PARITY_KEY, n);
        }
    } else if (flagged && (action == MON_PARITY_ADD || action == MON_PARITY_STRIP)) {
        fprintf(out, "%s: not changed: flagged %s; UNFLAG it first\n", shown, MON_XAT_PARITY_KEY);
        rc = 1;
    } else if (action == MON_PARITY_ADD || action == MON_PARITY_STRIP) {
        if (kind == MON_PARITY_MIXED) {
            fprintf(out, "%s: not changed: %s; %zu with bit 7 set, %zu with odd parity\n", shown,
                    mon_parity_kind_text(kind), c.bit7_set, c.odd);
            rc = 1;
        } else {
            size_t changed = (action == MON_PARITY_ADD) ? mon_parity_add_buf(buf, n)
                                                        : mon_parity_strip_buf(buf, n);
            if (changed && write_all(path, buf, n, why, sizeof why) != 0) {
                fprintf(out, "%s: %s\n", shown, why);
                rc = 1;
            } else {
                fprintf(out, "%s: %s, %zu of %zu bytes changed\n", shown,
                        action == MON_PARITY_ADD ? "parity added" : "parity stripped", changed, n);
            }
        }
    } else {
        fprintf(out, "%s: copy needs two names\n", shown);
        rc = 1;
    }
    free(buf);
    return rc;
}

int mon_parity_copy(FILE *out, MonParityAction action, const char *from, const char *to)
{
    char why[1200];
    char host[1024];
    const char *src = from, *dst = to;
    if (action == MON_PARITY_COPY_IN) {
        if (mon_parity_sintran_host_path(to, host, sizeof host, why, sizeof why) != 0) {
            fprintf(out, "%s\n", why);
            return 1;
        }
        dst = host;
    } else if (action == MON_PARITY_COPY_OUT) {
        if (mon_parity_sintran_host_path(from, host, sizeof host, why, sizeof why) != 0) {
            fprintf(out, "%s\n", why);
            return 1;
        }
        src = host;
    } else {
        fprintf(out, "not a copy\n");
        return 1;
    }
    uint8_t *buf;
    size_t n;
    if (read_all(src, &buf, &n, why, sizeof why) != 0) {
        fprintf(out, "%s: %s\n", from, why);
        return 1;
    }
    MonParityCount c;
    MonParityKind kind = mon_parity_check_buf(buf, n, &c);
    int rc = 0;
    if (kind == MON_PARITY_MIXED) {
        fprintf(out, "%s: not copied: %s; %zu with bit 7 set, %zu with odd parity\n", from,
                mon_parity_kind_text(kind), c.bit7_set, c.odd);
        rc = 1;
    } else {
        if (action == MON_PARITY_COPY_IN) {
            mon_parity_add_buf(buf, n);
        } else {
            mon_parity_strip_buf(buf, n);
        }
        if (write_all(dst, buf, n, why, sizeof why) != 0) {
            fprintf(out, "%s\n", why);
            rc = 1;
        } else if (action == MON_PARITY_COPY_IN &&
                   mon_xat_set_bool(dst, MON_XAT_PARITY_KEY, 0, why, sizeof why) != 0) {
            /* the copy holds the parity in its bytes, so a flag left from before is wrong */
            fprintf(out, "%s\n", why);
            rc = 1;
        } else {
            fprintf(out, "%s -> %s: %zu bytes, parity %s\n", from, to, n,
                    action == MON_PARITY_COPY_IN ? "added" : "stripped");
        }
    }
    free(buf);
    return rc;
}

void mon_parity_usage(FILE *out, const char *cmd)
{
    fprintf(out,
            "%s ADD <file>...           add even parity in bit 7 of every byte\n"
            "%s STRIP <file>...         clear bit 7 of every byte\n"
            "%s CHECK <file>...         say whether a file is plain, even parity or mixed\n"
            "%s COPY-IN <pc-file> <(USER)NAME:TYPE>   copy into the SINTRAN folder, parity added\n"
            "%s COPY-OUT <(USER)NAME:TYPE> <pc-file>  copy out of it, parity stripped\n"
            "%s FLAG <file>...          keep the file plain, mark it in NAME.TYPE.xat as kept\n"
            "                           with parity on SINTRAN (" MON_XAT_PARITY_KEY "): programs\n"
            "                           read it with parity, their writes are stripped\n"
            "%s UNFLAG <file>...        put the parity back into the file, clear the mark\n"
            "A mixed file (binary, or text with and without parity) is never changed or copied.\n",
            cmd, cmd, cmd, cmd, cmd, cmd, cmd);
}

int mon_parity_command(FILE *out, const char *cmd, int argc, char **argv, int sintran_names)
{
    MonParityAction action;
    if (argc < 2 || mon_parity_action_from_word(argv[0], &action) != 0) {
        mon_parity_usage(out, cmd);
        return 2;
    }
    if (action == MON_PARITY_COPY_IN || action == MON_PARITY_COPY_OUT) {
        if (argc != 3) {
            mon_parity_usage(out, cmd);
            return 2;
        }
        return mon_parity_copy(out, action, argv[1], argv[2]);
    }
    int rc = 0;
    for (int i = 1; i < argc; i++) {
        if (sintran_names) {
            char host[1024], why[1200];
            if (mon_parity_sintran_host_path(argv[i], host, sizeof host, why, sizeof why) != 0) {
                fprintf(out, "%s\n", why);
                rc = 1;
                continue;
            }
            if (mon_parity_file(out, action, host, argv[i]) != 0) rc = 1;
        } else if (mon_parity_file(out, action, argv[i], NULL) != 0) {
            rc = 1;
        }
    }
    return rc;
}
