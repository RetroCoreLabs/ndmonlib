/*
 * mon_s3cp.c - SINTRAN III's command processor parsing, ported step by step from the L07 carve (see mon_s3cp.h).
 * Spec: NDInsight tools/sintran-segment-carver/versions/L-VSX-500/re/command-processor/S3CP-PARSER/ (GCOM.md,
 * LOOKUP.md, GPAR.md, CLPAR.md, TCI-ETCI.md, ERROR-TEXTS.md); segments 003-S3CP (base 030000B) and 006-S3FS (base
 * 026000B). Each function names the routine it ports, each step the address. All numbers octal.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#include "mon_s3cp.h"

#include <string.h>

#define CR 015

/* ---- characters ---- */

/* TCI 027071B, ETCI 027170B: every character a..} (141B-175B) becomes A..] (101B-135B) as it is read, unless the
 * terminal is set for lower case (word 3 bit 5 and word -22 bit 7, not modelled: TCI-ETCI.md). */
int s3cp_case(int c) {
    return (c >= 0141 && c <= 0175) ? c - 040 : c;
}

/* CLASS 035434B: 1 for A-Z, 0-9 and '*', else 0 (LOOKUP.md section 2). */
int s3cp_class(int c) {
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '*';
}

/* The index of the CR that ends the line. */
static size_t line_end(const S3cpLine* l) {
    size_t i = 0;
    while (i <= S3CP_LINE_MAX && l->c[i] != CR) i++;
    return i;
}

/* CREAD: the character at B-145, B-145 moved on. Past the CR the buffer holds what an older line left there, which is
 * not modelled: a CR is given. */
static int cread(S3cpLine* l) {
    const int c = l->pos <= S3CP_LINE_MAX ? (unsigned char)l->c[l->pos] : CR;
    l->pos++;
    return c ? c : CR;
}

/* BACK: B-145 one back. */
static void back(S3cpLine* l) {
    if (l->pos) l->pos--;
}

/* SCAB 027321B: spaces passed over; the first other character is given and left to be read. */
static int scab(S3cpLine* l) {
    int c;
    while ((c = cread(l)) == ' ') {
    }
    back(l);
    return c;
}

/* GCOM 035567B as the line arrives here: at the terminal the line is EDIT's (EDIT.md, the host's editor); in a job
 * TAB is one space (035625B-035630B). The CR is stored (035632B-035635B); B-145 := 0 (035642B). The '@' a job line
 * starts with is taken off by the MODE reader before this. */
bool s3cp_line_set(S3cpLine* l, const char* text, bool job) {
    const size_t n = text ? strlen(text) : 0u;
    if (n > S3CP_LINE_MAX) return false;
    for (size_t i = 0; i < n; i++) {
        int c = s3cp_case((unsigned char)text[i]);
        if (job && c == 011) c = ' ';
        l->c[i] = (char)c;
    }
    l->c[n] = CR;
    l->c[n + 1u] = '\0';
    l->pos = 0;
    l->job = job;
    return true;
}

/* ---- SINCO 051611B, ABL1 035457B, COMAB 035344B ---- */

int s3cp_sinco_word(S3cpLine* l, char* word, size_t size, size_t* len) {
    size_t k = 0;
    int c;
    *len = 0;
    if (size) word[0] = '\0';
    /* 051613B SCAB: an empty or all-space line runs nothing (051614B-051616B -> LEAV2) */
    l->pos = 0;
    c = scab(l);
    if (c == CR) return S3CP_LINE_EMPTY;
    /* 051617B: B-145 := 0, the word is compared from the line's first character, spaces included */
    l->pos = 0;
    /* 051620B: a first non-space '(' calls 070130B first (not read) */
    if (c == '(') return S3CP_PAREN;
    /* ABL1 035457B: the typed word ends at the first character of class 0 that is not '-', given back (BACK) */
    for (;;) {
        c = cread(l);
        if (!s3cp_class(c) && c != '-') break;
        if (k + 1u < size) word[k] = (char)c;
        k++;
    }
    back(l);
    if (k + 1u > size) return S3CP_WORD; /* *len = 0 never: the caller sees the full length */
    word[k] = '\0';
    *len = k;
    return S3CP_WORD;
}

/* One typed character against one character of the name (ABL1 035457B): equal, or a typed '*' where the name has a
 * class-1 character (ITEM2-NAME-COMPARE-COMAB.md). */
static int char_fits(char typed, char c) {
    if (typed == c) return 1;
    return typed == '*' && s3cp_class((unsigned char)c);
}

/* ABL1 035457B (ITEM2-NAME-COMPARE-COMAB.md, summarised in LOOKUP.md section 2): parts cut at '-'; each typed part
 * the start of the name's part at the same place; fewer typed parts a shortening, more no match. Exact when the typed
 * word is the whole name. */
int s3cp_abl1(const char* typed, size_t len, const char* name) {
    const size_t nlen = strlen(name);
    size_t i = 0;
    const char* cmd = name;
    if (len == nlen) {
        size_t k = 0;
        while (k < len && (typed[k] == '-' || name[k] == '-' ? typed[k] == name[k] : char_fits(typed[k], name[k])))
            k++;
        if (k == len) return 0;
    }
    while (i < len) {
        while (i < len && typed[i] != '-') {
            if (*cmd == '\0' || *cmd == '-' || !char_fits(typed[i], *cmd)) return -1;
            cmd++;
            i++;
        }
        if (i == len) return 1;
        while (*cmd && *cmd != '-') cmd++;
        if (*cmd != '-') return -1;
        cmd++;
        i++;
    }
    return 1;
}

int s3cp_comab(const char* word, size_t len, const char* const* table, size_t n, size_t* at) {
    size_t hits = 0;
    /* The empty word matches the empty-name record 255 (054073B) exactly; the exact match returns at once (LOOKUP.md
     * section 3). The record is not in the host's list of names, so it is answered here. */
    if (len == 0) return S3CP_RECORD_255;
    /* 035344B: one walk in table order; the first exact match returns at once, shortenings are counted. Records whose
     * class word has bit 15 set are skipped (the bits are not read: none is skipped here). */
    for (size_t k = 0; k < n; k++) {
        const int r = s3cp_abl1(word, len, table[k]);
        if (r == 0) {
            if (at) *at = k;
            return S3CP_FOUND;
        }
        if (r == 1 && hits++ == 0 && at) *at = k;
    }
    if (hits == 0) return S3CP_NONE;
    return hits == 1u ? S3CP_FOUND : S3CP_AMBIGUOUS;
}

/* ---- GPAR 035673B-036271B ---- */

/* SRCHI 036667B with table 035652B: space 0, comma 1, CR 2, anything else 3. */
static int srchi_sep(int c) {
    return c == ' ' ? 0 : c == ',' ? 1 : c == CR ? 2 : 3;
}

/* 036243B: the error return. XGPAR (B-166 = 2) prints nothing; GPAR and AGPAR (B-166 = 0) end the caller too
 * (036257B). */
static int gpar_error(int b166, unsigned err, S3cpOut* out) {
    out->err = err;
    out->printed = b166 != 2;
    out->ends_caller = b166 == 0;
    return S3CP_ERROR;
}

/* 036157B-036166B: the end check after a value: the next character must be a space, comma or CR, else 174B; it is
 * given back. */
static int gpar_end(S3cpLine* l, int b166, S3cpOut* out) {
    const int c = cread(l);
    if (srchi_sep(c) == 3) return gpar_error(b166, S3CP_ERR_ILLEGAL_PARAMETER, out);
    back(l);
    return S3CP_OK;
}

int s3cp_gpar(S3cpLine* l, S3cpGparEntry entry, const char* desc, bool resume, S3cpOut* out) {
    /* 035673B-035720B: B-166, B-167 per entry */
    static const int b166s[] = {1, 1, 0, 2, 0};
    static const int b167s[] = {1, 0, 1, 0, 0};
    const int b166 = b166s[entry], b167 = b167s[entry];
    int c;
    memset(out, 0, sizeof *out);
    if (l->pos > line_end(l)) {
        out->why = "a parameter read past the line end";
        return S3CP_NOT_PORTED;
    }
    if (!resume) {
        /* 035727B: one character, a space or comma is the separator */
        c = cread(l);
        switch (srchi_sep(c)) {
        case 2:
            /* 035741B: the question (text from the word after the descriptor) and a new line by GCOM; the caller
             * reads it and comes back with resume (035750B) */
            back(l);
            out->question = desc + 2;
            return S3CP_ASK;
        case 3:
            l->pos = 0; /* 035746B: read again from the line's start */
            break;
        default:
            break;
        }
    }
    /* 035750B: SCAB, further spaces passed over */
    c = scab(l);
    /* 035751B: the A-entries take a CR or comma here as an empty parameter */
    if (b167 && (c == CR || c == ',')) return S3CP_EMPTY;
    /* 035766B: the first descriptor character, table 035656B */
    switch (desc[0]) {
    case 'I': { /* 036012B */
        int radix = (unsigned char)desc[1];
        uint16_t v8 = 0, v10 = 0, v;
        int n89 = 0, neg;
        c = cread(l); /* 036017B */
        neg = c == '-';
        if (!neg) back(l);
        for (;;) { /* 036030B */
            int d;
            c = cread(l);
            d = c - '0';
            if (d < 0 || d > 9) break;
            if (d > 7) n89++;
            v8 = (uint16_t)(v8 * 8u + (unsigned)d);
            v10 = (uint16_t)(v10 * 10u + (unsigned)d);
        }
        if (c == 'D' || c == 'B') radix = c; /* 036055B: the suffix is taken */
        else back(l);
        if (radix == 'D') { /* 036067B */
            v = v10;
        } else {
            if (n89) return gpar_error(b166, S3CP_ERR_NOT_OCTAL, out); /* 036240B */
            v = v8;
        }
        if (neg) v = (uint16_t)(0u - v); /* 036100B */
        out->value = (int16_t)v;
        return gpar_end(l, b166, out);
    }
    case 'S': { /* 036212B: any character but space, comma, CR, into 145116B */
        size_t k = 0;
        for (;;) {
            c = cread(l);
            if (srchi_sep(c) < 3) break;
            if (k >= 0150u) {
                out->why = "a GPAR string past OWRIT's index 150B (EDIT.md section 4, the message not read)";
                return S3CP_NOT_PORTED;
            }
            out->text[k++] = (char)c;
        }
        back(l);
        out->text[k] = '\0';
        return gpar_end(l, b166, out);
    }
    case 'N': /* 036236B: A := B-145 */
        out->value = (int32_t)l->pos;
        return S3CP_OK;
    case 'R':
        out->why = "GPAR R (036116B): the name lookup 037720B is not read";
        return S3CP_NOT_PORTED;
    case 'G':
        out->why = "GPAR G (036272B): the segment lookup 037711B is not read";
        return S3CP_NOT_PORTED;
    default: /* 036242B */
        return gpar_error(b166, S3CP_ERR_ILLEGAL_PARAMETER, out);
    }
}

/* ---- CLPAR 044777B ---- */

int s3cp_clpar_text(S3cpLine* l, char type, bool resume, S3cpOut* out, bool* missing) {
    size_t n = 0;
    int c;
    *missing = false;
    out->text[0] = '\0';
    if (l->pos > line_end(l)) {
        out->why = "a parameter read past the line end (045204B after 81 characters)";
        return S3CP_NOT_PORTED;
    }
    if (!resume) {
        /* 045125B: spaces before are passed over (not for X); a CR means the parameter is missing */
        for (;;) {
            c = (unsigned char)l->c[l->pos];
            if (c == CR) {
                /* 046026B: in a job the parameter is empty and nothing is asked */
                if (l->job) {
                    *missing = true;
                    return S3CP_OK;
                }
                /* 046035B: the question; 'P' reads with no echo (046040B), else GCOM 035567B */
                out->secret = type == 'P';
                return S3CP_ASK;
            }
            if (type != 'X' && c == ' ') {
                l->pos++;
                continue;
            }
            break;
        }
    } else {
        /* 046072B: the answer line, read position 0; spaces passed over */
        while (l->c[l->pos] == ' ') l->pos++;
    }
    /* 045145B-045204B: up to 81 characters; a space or comma ends it and is taken (not for X), a CR stays */
    while (n <= 0120u) {
        c = (unsigned char)l->c[l->pos];
        if (c == CR) {
            out->text[n] = '\0'; /* 045205B */
            return S3CP_OK;
        }
        if (type != 'X' && (c == ' ' || c == ',')) break;
        out->text[n++] = (char)c;
        l->pos++;
    }
    l->pos++; /* 045204B: the separator, or after 81 characters the 82nd whatever it is */
    out->text[n] = '\0';
    return S3CP_OK;
}

int s3cp_clpar_number(const char* text, char second, S3cpOut* out) {
    size_t len = strlen(text);
    size_t i = 0;
    bool octal;
    bool neg = false;
    uint32_t v = 0;
    out->value = 0;
    if (len == 0) return S3CP_OK; /* 045361B: an empty number is 0 */
    /* 045367B-045401B: a B or D at the end; else the second descriptor character */
    if (text[len - 1u] == 'B') {
        octal = true;
        len--;
    } else if (text[len - 1u] == 'D') {
        octal = false;
        len--;
    } else {
        octal = second == 'B';
    }
    if (len && text[0] == '-') { /* 045467B, 045550B */
        neg = true;
        i = 1;
    }
    for (; i < len; i++) {
        const int c = (unsigned char)text[i];
        if (octal) {
            if (c < '0' || c > '7') { /* 045550B-045602B */
                out->err = S3CP_ERR_NOT_OCTAL_CLPAR;
                out->printed = true;
                return S3CP_ERROR;
            }
            v = v * 8u + (uint32_t)(c - '0');
        } else {
            if (c < '0' || c > '9') { /* 045513B-045522B */
                out->err = S3CP_ERR_NOT_DECIMAL;
                out->printed = true;
                return S3CP_ERROR;
            }
            v = v * 10u + (uint32_t)(c - '0'); /* 32 bits, no overflow test */
        }
    }
    if (neg) v = 0u - v; /* 045621B */
    out->value = (int32_t)v;
    return S3CP_OK;
}

static int clpar_error(unsigned err, S3cpOut* out) {
    out->err = err;
    out->printed = true;
    return S3CP_ERROR;
}

/* 045220B-045347B: the S? character sets */
static bool s_allowed(char t1, int c) {
    if (s3cp_class(c) && c != '*') return true;
    if (c == '-' || c == '\'') return true;
    if (t1 == 'A') return false;
    if (c == ':') return true;
    if (t1 == 'U') return false;
    if (c == '(' || c == ')' || c == ';' || c == '"' || c == '.') return true;
    if (t1 == 'F') return false;
    return c == '*';
}

int s3cp_clpar_string(const char* text, char t1, size_t size, S3cpOut* out) {
    /* 045220B-045347B: each character tested for the set until the ' end mark; past T characters 44B */
    const size_t len = strlen(text);
    for (size_t i = 0; i < size; i++) {
        const int c = i < len ? (unsigned char)text[i] : '\'';
        if (c == '\'') return S3CP_OK;
        if (!s_allowed(t1, c)) return clpar_error(S3CP_ERR_ILLEGAL_CHARACTER, out);
    }
    if (len == size) return S3CP_OK; /* exactly T characters, buffer full, no terminator */
    return clpar_error(S3CP_ERR_TOO_LONG, out);
}

int s3cp_clpar(S3cpLine* l, const char* desc, size_t size, bool resume, S3cpOut* out) {
    const char t0 = desc[0], t1 = desc[1];
    char p[S3CP_PARAM_MAX + 2u];
    bool missing;
    size_t len;
    int r;
    memset(out, 0, sizeof *out);
    /* 045004B-045076B: the descriptor */
    if (!((t0 == 'P') || (t0 == 'X') || (t0 == 'S' && (t1 == 'A' || t1 == 'U' || t1 == 'F' || t1 == 'S')) ||
          (t0 == 'I' && (t1 == 'D' || t1 == 'B')) || (t0 == 'A' && (t1 == 'L' || t1 == 'O'))))
        return S3CP_BAD_DESCRIPTOR;
    r = s3cp_clpar_text(l, t0, resume, out, &missing);
    if (r == S3CP_ASK) out->question = desc + 2;
    if (r != S3CP_OK) return r;
    len = strlen(out->text);
    memcpy(p, out->text, len);
    p[len] = '\''; /* 045205B: the end mark */
    switch (t0) {
    case 'S': { /* 045220B-045347B; a ' inside the text ends the string there */
        const int rs = s3cp_clpar_string(out->text, t1, size, out);
        char* q = strchr(out->text, '\'');
        if (rs == S3CP_OK && q) *q = '\0';
        return rs;
    }
    case 'I': /* 045361B-045656B */
        return s3cp_clpar_number(out->text, t1, out);
    case 'A': { /* 045714B-046025B */
        uint32_t v = 0;
        for (size_t i = 0; i < len; i++) {
            const int c = (unsigned char)p[i];
            if (c == 'R') v |= 1u;
            else if (c == 'W') v |= 2u;
            else if (c == 'A') v |= 4u;
            else if (c == 'C') v |= 010u;
            else if (t1 == 'L' && c == 'D') v |= 020u;
            else if (t1 == 'L' && c == 'N') v |= 040u;
            else if (t1 == 'O' && c == 'X') v |= 020u;
            else return clpar_error(S3CP_ERR_ILLEGAL_CHARACTER, out);
        }
        out->value = (int32_t)v;
        return S3CP_OK;
    }
    case 'X': /* 045430B-045461B: no character test */
        if (len > size) return clpar_error(S3CP_ERR_TOO_LONG, out);
        return S3CP_OK;
    default: /* 'P' */
        if (t1 == 'P') {
            if (len > size) return clpar_error(S3CP_ERR_TOO_LONG, out);
            return S3CP_OK;
        }
        {
            /* 045673B-045705B: h := (h rotated left 3) + c, 16 bits; D is B[14], not cleared on this path */
            uint16_t h = 0;
            for (size_t i = 0; i < len; i++) {
                h = (uint16_t)((uint16_t)(h << 3) | (uint16_t)(h >> 13));
                h = (uint16_t)(h + (unsigned char)p[i]);
            }
            out->value = h;
            return S3CP_OK;
        }
    }
}

/* ---- the kind of a command ---- */

/* 3COMT records whose word 1 is 177777B (S3FS commands, run through FILSYS 016561B), cmdtable-L07.generated.md
 * records 134-253 (204, 224-227, 239, 240 are not). */
static const char* const s3fs_commands[] = {
    "CREATE-DIRECTORY", "RENAME-DIRECTORY", "ENTER-DIRECTORY", "RELEASE-DIRECTORY", "SET-DEFAULT-DIRECTORY",
    "LIST-DIRECTORIES-ENTERED", "DUMP-DIRECTORY-ENTRY", "CHANGE-DIRECTORY-ENTRY", "CREATE-USER", "DELETE-USER",
    "RENAME-USER", "GIVE-USER-SPACE", "TAKE-USER-SPACE", "LIST-USERS", "DUMP-USER-ENTRY", "CHANGE-USER-ENTRY",
    "CHANGE-PASSWORD", "CLEAR-PASSWORD", "CREATE-FRIEND", "DELETE-FRIEND", "SET-FRIEND-ACCESS", "LIST-FRIENDS",
    "CREATE-FILE", "CREATE-NEW-VERSION", "ALLOCATE-FILE", "ALLOCATE-NEW-VERSION", "EXPAND-FILE", "DELETE-FILE",
    "RENAME-FILE", "SET-TERMINAL-FILE", "SET-PERIPHERAL-FILE", "SET-FILE-ACCESS", "LIST-FILES", "DUMP-OBJECT-ENTRY",
    "CHANGE-OBJECT-ENTRY", "DIRECTORY-STATISTICS", "USER-STATISTICS", "FILE-STATISTICS", "OPEN-FILE", "CONNECT-FILE",
    "CLOSE-FILE", "LIST-OPEN-FILES", "SET-BLOCK-SIZE", "SET-PERMANENT-OPEN", "SET-BYTE-POINTER", "SET-BLOCK-POINTER",
    "RESERVE-FILE", "RELEASE-FILE", "WHERE-IS-FILE", "RTOPEN-FILE", "RTCONNECT-FILE", "RTCLOSE-FILE", "SCRATCH-OPEN",
    "DUMP-PAGE", "CHANGE-PAGE", "DUMP-BIT-FILE", "CHANGE-BIT-FILE", "TEST-DIRECTORY", "REGENERATE-DIRECTORY",
    "COPY-DIRECTORY", "COPY-FILE", "RESERVE-DEVICE-UNIT", "RELEASE-DEVICE-UNIT", "SAVE-DIRECTORY", "COPY-DEVICE",
    "LIST-RTOPEN-FILES", "START-SPOOLING", "STOP-SPOOLING", "ABORT-PRINT", "LIST-SPOOLING-QUEUE",
    "APPEND-SPOOLING-FILE", "DELETE-SPOOLING-FILE", "GIVE-SPOOLING-PAGES", "TAKE-SPOOLING-PAGES",
    "SPOOLING-PAGES-LEFT", "RESTART-PRINT", "SET-DEFAULT-FILE-ACCESS", "DELETE-USERS-FILES", "SET-TEMPORARY-FILE",
    "SET-NUMBER-OF-PRINT-COPIES", "FORWARD-SPACE-PRINT", "BACKSPACE-PRINT", "DEFINE-SPOOLING-CONDITIONS",
    "STOP-PRINT", "START-PRINT", "MOVE-SPOOLING-QUEUE-ENTRY", "REMOVE-FROM-SPOOLING-QUEUE", "SET-SPOOLING-FORM",
    "LIST-SPOOLING-FORM", "SET-MAIN-DIRECTORY", "RESERVE-DIRECTORY", "UNRESERVE-DIRECTORY",
    "SET-DEFAULT-REMOTE-SYSTEM", "RESET-DEFAULT-REMOTE-SYSTEM", "RESERVE-OPEN-FILE-ENTRIES",
    "RELEASE-OPEN-FILE-ENTRIES", "RTRESERVE-OPEN-FILE-ENTRIES", "RTRELEASE-OPEN-FILE-ENTRIES",
    "CLEAR-DEFAULT-DIRECTORY", "CLEAR-MAIN-DIRECTORY", "GIVE-OBJECT-BLOCKS", "TAKE-OBJECT-BLOCKS",
    "SET-INITIAL-FRIEND-ACCESS", "SET-INITIAL-FILE-ACCESS", "LIST-MASS-STORAGE-UNITS", "DEFINE-MASS-STORAGE-UNIT",
    "DELETE-MASS-STORAGE-UNIT", "UNLOCK-DIRECTORY", "SET-MASS-STORAGE-SIZE", "SET-DIRECTORY-UNAVAILABLE",
    "SET-DIRECTORY-AVAILABLE", "LIST-ALL-OPEN-FILES", "FILE-SYSTEM-ERROR-MESSAGES",
};

bool s3cp_is_s3fs(const char* command) {
    if (!command) return false;
    for (size_t i = 0; i < sizeof s3fs_commands / sizeof s3fs_commands[0]; i++) {
        if (strcmp(s3fs_commands[i], command) == 0) return true;
    }
    return false;
}
