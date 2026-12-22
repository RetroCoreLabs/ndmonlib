/*
 * mon_s3cp.h - SINTRAN III's command processor parsing (S3CP and the S3FS parameter reader), ported step by step from
 * the L07 carve: NDInsight tools/sintran-segment-carver/versions/L-VSX-500/re/command-processor/S3CP-PARSER/
 * (README.md and one file per routine). Every function names the routine address it ports; all addresses octal.
 *
 * The line is the command line buffer 144744B with the read position B-145 (M[144033]); job is B-103 != 0 (a MODE or
 * batch job). What is not ported is named at the function and returns S3CP_NOT_PORTED, never a guess.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#ifndef NDMON_MON_S3CP_H
#define NDMON_MON_S3CP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The line buffer. EDIT and OWRIT stop a line at index 150B (104 characters, EDIT.md section 4); a host line longer
 * than the buffer here is refused by s3cp_line_set. */
/* The P word that ESCOP's SRB 10 (L07 resident common code 002175B) stores into the escape block ESCBL
 * 144330B: the address after the SRB. S3CP prints it in USER BREAK AT when ESCER does not copy the program's
 * P over it (NDInsight re/kernel-carving/TERMINAL-ESCAPE/README.md section 5). */
#define MON_L07_ESCOP_SRB_P 02176u

#define S3CP_LINE_MAX 512u
/* CLPAR keeps at most 81 characters of a parameter (index 0..120B, 045147B) */
#define S3CP_PARAM_MAX 0121u

typedef struct S3cpLine {
    char c[S3CP_LINE_MAX + 2u]; /* the line, ended by CR (015) */
    size_t pos;                 /* B-145 */
    bool job;                   /* B-103 != 0 */
} S3cpLine;

/* Results */
enum {
    S3CP_OK = 0,           /* a value or a string                                         */
    S3CP_EMPTY = 1,        /* an empty parameter (the A-entries of GPAR only)              */
    S3CP_ERROR = 2,        /* error number in err (MON 64 text); printed by the caller     */
    S3CP_ASK = 3,          /* a missing parameter: question to print, then a new line      */
    S3CP_BAD_DESCRIPTOR = 4, /* CLPAR: $ILLEGAL DESCRIPTOR STRING.$ (045077B)             */
    S3CP_NOT_PORTED = 5,   /* code not read yet: why names it                              */
};

/* SINCO's word (051611B) */
enum {
    S3CP_WORD = 0,       /* a word: COMAB looks it up                                         */
    S3CP_LINE_EMPTY = 1, /* an empty or all-space line: nothing runs (051616B)                */
    S3CP_PAREN = 2,      /* the first character after spaces is '(': 070130B is called first   */
};

/* COMAB (035344B) */
enum {
    S3CP_FOUND = 0,       /* exact, or one shortening                                     */
    S3CP_NONE = -1,       /* no command: RECOVER                                           */
    S3CP_AMBIGUOUS = -2,  /* 341B AMBIGUOUS COMMAND                                        */
    S3CP_RECORD_255 = -3, /* the empty-name record 255 (054073B): EXIT, nothing runs       */
};

/* GPAR's five entries (035673B-035720B, GPAR.md section 1) */
typedef enum { S3CP_SAGPA, S3CP_SGPAR, S3CP_AGPAR, S3CP_XGPAR, S3CP_GPAR_ENTRY } S3cpGparEntry;

/* The error numbers of the S3ERRP table (word 034253B + n, ERROR-TEXTS.md) the readers give */
#define S3CP_ERR_ILLEGAL_CHARACTER 021u
#define S3CP_ERR_NOT_DECIMAL 023u
#define S3CP_ERR_NOT_OCTAL_CLPAR 024u
#define S3CP_ERR_TOO_LONG 044u
#define S3CP_ERR_ILLEGAL_PARAMETER 0174u
#define S3CP_ERR_ILLEGAL_SEGMENT 0336u
#define S3CP_ERR_NOT_OCTAL 0337u
#define S3CP_ERR_AMBIGUOUS_COMMAND 0341u
#define S3CP_ERR_PROTECTED_COMMAND 0342u

typedef struct S3cpOut {
    int32_t value;                   /* a number: GPAR 16 bits sign-extended, CLPAR 32 bits     */
    char text[S3CP_LINE_MAX + 2u];   /* a string (145116B), without its ' end mark              */
    unsigned err;                    /* S3CP_ERROR: the error number                             */
    bool ends_caller;                /* GPAR/AGPAR error: the calling command ends too (036257B) */
    bool printed;                    /* the error text is to be printed (all entries but XGPAR)  */
    bool secret;                     /* S3CP_ASK from CLPAR 'P': no echo (046040B)               */
    const char* question;            /* S3CP_ASK: the question text                              */
    const char* why;                 /* S3CP_NOT_PORTED                                          */
} S3cpOut;

/* TCI 027071B / ETCI 027170B: a..} become A..] as they are read. */
int s3cp_case(int c);
/* CLASS 035434B: 1 for A-Z, 0-9 and '*', else 0. */
int s3cp_class(int c);

/* The line as GCOM (035567B) leaves it: every character through s3cp_case, TAB one space in a job (035625B), a CR at
 * the end, B-145 = 0. False when the line does not fit the buffer. */
bool s3cp_line_set(S3cpLine* l, const char* text, bool job);

/* SINCO's first steps (051611B-051623B) and the word ABL1 compares (035457B): the word is read from position 0 up to
 * the first character that is neither class 1 nor '-'; that character is left at the read position (BACK). */
int s3cp_sinco_word(S3cpLine* l, char* word, size_t size, size_t* len);

/* ABL1 (035457B): 0 exact, 1 a shortening, -1 no match. */
int s3cp_abl1(const char* typed, size_t len, const char* name);

/* COMAB (035344B): one walk over the table in order. at = the record. */
int s3cp_comab(const char* word, size_t len, const char* const* table, size_t n, size_t* at);

/* GPAR family (035673B-036271B). desc: two descriptor characters, then the question. resume: the line was just read
 * as the answer to this parameter's question (continue at 035750B). */
int s3cp_gpar(S3cpLine* l, S3cpGparEntry entry, const char* desc, bool resume, S3cpOut* out);

/* CLPAR (044777B). desc: two type characters, then the question. size: T, the output buffer in characters (strings).
 * resume: the line was just read as the answer to the question (continue at 046072B). */
int s3cp_clpar(S3cpLine* l, const char* desc, size_t size, bool resume, S3cpOut* out);

/* CLPAR's text reading only (045125B-045217B and 046026B), for a caller whose descriptor is not read yet: the
 * parameter text in out->text, S3CP_ASK when it is missing at the terminal, S3CP_OK (and out->text empty, *missing
 * set) when it is missing in a job. */
int s3cp_clpar_text(S3cpLine* l, char type, bool resume, S3cpOut* out, bool* missing);

/* CLPAR's S? check (045220B-045347B) of a parameter text: t1 'A', 'U', 'F' or 'S', size T. 21B for a character
 * the set does not hold, 44B when longer than T. */
int s3cp_clpar_string(const char* text, char t1, size_t size, S3cpOut* out);

/* CLPAR's I? conversion (045361B-045656B) of a parameter text: default 'D' decimal, 'B' octal. */
int s3cp_clpar_number(const char* text, char second, S3cpOut* out);

/* Is the command an S3FS command (3COMT word 1 = 177777B: kind -1, through FILSYS 016561B, cmdtable-L07.generated.md
 * records 134-253)? Its parameters are read by CLPAR. */
bool s3cp_is_s3fs(const char* command);

#endif
