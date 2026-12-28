/*
 * mon_command_line.c - the list of commands and the @ prompt's lookup, cut and questions. See
 * include/ndmon/mon_command_line.h. Every text and order below was printed by SINTRAN III VSX/500 L
 * on lane 2 (nd-lang docs/measurements/sintran-command-lines-2026-12-02.md), unless said otherwise.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#include "ndmon/mon_command_line.h"

#include "ndmon/mon_batch.h"

#include "mon_command_priv.h"
#include "ndmon/mon.h"
#include "ndmon/mon_clock.h"
#include "ndmon/mon_config.h"
#include "ndmon/mon_file_rights.h"
#include "ndmon/mon_error_text.h"
#include "ndmon/mon_errors.h"
#include "ndmon/mon_file_table.h"
#include "ndmon/mon_parity.h"
#include "ndmon/mon_password.h"
#include "ndmon/mon_path.h"
#include "ndmon/mon_mode.h"
#include "mon_rt_table.h"
#include "mon_timeq.h"
#include "mon_rt.h"
#include "mon_rt_loader.h"
#include "mon_s3cp.h"
#include "mon_s3cp_cmdtable_gen.h"
#include "ndmon/mon_session.h"
#include "ndmon/mon_standard_domains.h" /* LIST-REENTRANT's ND-500 lines */
#include "ndmon/mon_segments.h"
#include "ndmon/mon_terminal_state.h"
#include "ndmon/mon_xmsg.h"
#include "ndmon/mon_xat.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "mon_binary.h"
#include "mon_host_files.h"
#include "mon_wait.h"

#define MAX_FIELDS 8
#define FIELD_MAX 96

/* The parameters of a line. A field after the last separator that holds nothing is there (n counts
 * it) or not, as the row's last_empty_asks says. */
typedef struct Fields {
    char f[MAX_FIELDS][FIELD_MAX];
    int n;
    unsigned answered; /* bit i: field i was typed at its question */
} Fields;

typedef int (*RowFn)(const Fields* f, const char* text, char* why, size_t why_max);

typedef struct Row {
    const char* name;
    unsigned doors;
    MonCommandFn program_fn;   /* at the doors of a program */
    RowFn fn;                  /* at the prompt */
    const char* prompts[4];    /* in the order asked; an answer fills the next field(s) */
    bool last_empty_asks;      /* "NAME," asks for the second parameter as "NAME" does */
    bool whole_text;           /* fn takes the text as it stands and asks itself, once */
    RowFn before_ask;          /* looks at what is there before a question: DONE ends the command */
    unsigned char job;         /* a missing parameter inside a MODE job: JOB_* below */
    bool clpar;                /* not read: which reader a command has follows from 3COMT word 1, s3cp_is_s3fs */
} Row;

/* A missing parameter inside a MODE job (nd-lang docs/measurements/sintran-command-lines-2026-12-02.md section 3, mode
 * files MP1 to MP8 on lane 2). JOB_ASKS: the question is printed and the job's next line is the answer (HELP DATCL and
 * MODE MPI printed OUTPUT FILE: and took "@CC P3 END"). JOB_NOT_ASKED: no question, the parameter stays missing
 * (CREATE-FILE PQ1:DATA: NOT DECIMAL NUMBER; RENAME-FILE ZZZ:DATA: nothing; LIST-FILES ZZ and LIST-USERS LANE2 listed
 * to the terminal). 0: not measured, the command stops by name. */
enum { JOB_NOT_MEASURED = 0, JOB_ASKS = 1, JOB_NOT_ASKED = 2 };

/* The question open in a session. */
struct MonCommandPending {
    const Row* row;
    Fields fields;
    S3cpLine line;             /* the line or the last answer as CLPAR reads it: 144744B, B-145 */
    bool password;             /* CHANGE-PASSWORD */
    char params[512];
    char* answers[2];
    int asked;
    MonPasswordJob job;
    bool job_open;
    bool remote;               /* a job on another system's files runs for this line (MON_COMMAND_REMOTE) */
    /* change_password and whole hand on a question taken from a step's why text, so the prompt
     * holds as much as that text does */
    char prompt[sizeof(((MonCommandStep*)0)->why)];
};

static void drop(struct MonCommandPending* p) {
    if (!p) return;
    for (int i = 0; i < 2; i++) {
        if (!p->answers[i]) continue;
        mon_password_wipe(p->answers[i], strlen(p->answers[i]));
        free(p->answers[i]);
    }
    if (p->job_open) mon_command_password_drop(&p->job);
    mon_password_wipe(p, sizeof *p);
    free(p);
}

void mon_command_pending_drop(MonSession* s) {
    if (s->pending_command && s->pending_command->remote) mon_command_remote_drop(s);
    drop(s->pending_command);
    s->pending_command = NULL;
}

void mon_command_cancel(void) {
    mon_command_pending_drop(mon_session());
}

static int no(char* why, size_t why_max, const char* text) {
    if (why && why_max) snprintf(why, why_max, "%s", text);
    return MON_COMMAND_NOT_SUPPORTED;
}

/* An empty line and the error text, as the file system's commands print a refusal. */
static int refuse(uint32_t code) {
    mon_print_error_text(code);
    return MON_COMMAND_DONE;
}

/* The same with an empty line after it, as the commands of the command processor do (HELP,
 * SET-TERMINAL-TYPE). */
static int refuse_framed(uint32_t code) {
    mon_print_error_text(code);
    mon_command_put_text("\r\n");
    return MON_COMMAND_DONE;
}

static const char* field(const Fields* f, int i) {
    return i < f->n ? f->f[i] : "";
}

/* Cuts text at commas and spaces: spaces, or one comma with spaces around it, are one separator
 * (CREATE-FILE CQ5 ,0; CQ6:DATA, 0; CFB:DATA 0). 0, or -1 when it does not fit. */
static int cut(const char* p, Fields* f) {
    while (*p == ' ') p++;
    if (*p == '\0') return 0;
    for (;;) {
        size_t k = 0;
        if (f->n >= MAX_FIELDS) return -1;
        while (*p && *p != ' ' && *p != ',') {
            if (k + 1u >= FIELD_MAX) return -1;
            f->f[f->n][k++] = *p++;
        }
        f->f[f->n++][k] = '\0';
        while (*p == ' ') p++;
        if (*p == '\0') return 0;
        if (*p == ',') {
            p++;
            while (*p == ' ') p++;
            if (*p == '\0') {        /* a comma at the end: one more field, empty */
                if (f->n >= MAX_FIELDS) return -1;
                f->f[f->n++][0] = '\0';
                return 0;
            }
        }
    }
}

/* A SINTRAN file name with the checks CREATE-FILE and RENAME-FILE made, as far as they were
 * measured: 0, a SINTRAN error, or MON_NAME_NOT_MEASURED with why set. Longer than 16, or a type
 * longer than 4: 044B. '_' and a quote: 021B (a quote first is the caller's). */
static int check_name(const char* spec, SintranFileName* fn, char* why, size_t why_max) {
    const char* p = spec;
    size_t n;
    if (*p == '(') {
        const char* e = strchr(p, ')');
        if (e) p = e + 1;
    }
    for (const char* q = p; *q; q++) {
        if (*q == '_' || *q == '"') return MON_ERR_ILLEGAL_CHARACTER;
    }
    n = strcspn(p, ":;");
    if (n > 16u) return MON_ERR_TOO_LONG_PARAMETER;
    if (p[n] == ':' && strcspn(p + n + 1, ";") > 4u) return MON_ERR_TOO_LONG_PARAMETER;
    return mon_check_sintran_name(spec, fn, why, why_max);
}

/* Is an OUTPUT FILE: the terminal? */
static bool output_is_terminal(const char* out) {
    return strcasecmp(out, "TERMINAL") == 0 || strcasecmp(out, "TERM") == 0;
}

/* Opens an output file for sequential write: 0 and *file; the code of the refusal; -1 not measured. The type is SYMB
 * when none is given; "NAME" in quotes makes a new file; an unquoted one must be there, and keeps no more than what is
 * written to it. (LIST-FILES M1 to "LF1:SYMB", "LF2", LF2, M1:MODE; refused: LF1:DATA and "LF1:SYMB" again,
 * "(SYSTEM)LF5:SYMB", (SYSTEM)NOSUCH5, (SYSTEM)MON-CALL-NAMES-A:DATA, "LF_6".) */
static int output_open(const char* out, int* file, char* why, size_t why_max) {
    char path[512], text[200];
    const size_t len = strlen(out);
    int r;
    if (out[0] == '"') {
        char inner[FIELD_MAX];
        SintranFileName fn;
        if (len < 3u || out[len - 1u] != '"') {
            (void)no(why, why_max, "an output file with an empty name in quotes, or an unclosed quote");
            return -1;
        }
        memcpy(inner, out + 1, len - 2u);
        inner[len - 2u] = '\0';
        if (strcasecmp(inner, "LINE-PRINTER") == 0) return MON_ERR_FILE_ALREADY_EXISTS;   /* the same measurement */
        r = check_name(inner, &fn, why, why_max);
        if (r == MON_NAME_NOT_MEASURED) return -1;
        if (r) return r;
        if (fn.user[0] && strcasecmp(fn.user, mon_config_get_current_user()) != 0) {
            if (strcasecmp(fn.user, "SYSTEM") == 0) return MON_ERR_NOT_DIRECTORY_ACCESS;
            (void)no(why, why_max, "a new output file of another user than SYSTEM");
            return -1;
        }
    } else {
        /* The pack's printer: its peripheral file is there, with no device behind it. LIST-FILES GTPA,LINE-PRINTER
         * gave NO SUCH LOGICAL UNIT (033B) and "LINE-PRINTER" FILE ALREADY EXISTS, each between an empty line and the
         * prompt (nd-lang terminal-numbers-2026-12-02.md section 11, SYSTEM on lane 2). Another peripheral is looked
         * up as a file (FLOPPY-DISC-1 and TERMINAL-60 gave NO SUCH FILE NAME there, as here). */
        if (strcasecmp(out, "LINE-PRINTER") == 0) return 033;
        text[0] = '\0';
        /* A name without a user that the own user does not have is SYSTEM's file when SYSTEM has it, as MON 50B
         * looks up (GFILI): nd-lang probes MR70U and MR70V on lane 2 (2026-12-23, SYSTEM after 241B NewUser RONNY,
         * "MODE (SYSTEM)Q70M:MODE,Q70U:SYMB" with only SYSTEM holding Q70U:SYMB): with public RWA on it SYSTEM's file
         * was written (20 bytes before, 131 after) and RONNY got none; with public R only it answered NOT WRITE
         * ACCESS. The write right is the open's to check below. The UE installer's MODE ... ,UE-TEMP:SYMB after 241B
         * to USER-ENVIRONMENT is this case. */
        r = mon_file_host_path_read_lookup(out, "SYMB", path, sizeof path, text, sizeof text);
        if (r == MON_ERR_NO_SUCH_FILE_NAME) {
            if (!mon_name_is_terminal(out)) return r;
            (void)no(why, why_max, "TERMINAL shortened to less than TERM");
            return -1;
        }
        if (r != 0 && r != MON_ERR_NOT_DIRECTORY_ACCESS) {
            /* The look-up's answer and its own reason go into the stop, so the case can be measured on lane 2 */
            char what[300];
            snprintf(what, sizeof what, "this name of an output file (the look-up answered %d%s%s)", r,
                     text[0] ? ": " : "", text);
            (void)no(why, why_max, what);
            return -1;
        }
    }
    r = mon_file_open(out, "SYMB", ACCESS_SEQ_WRITE);
    if (r >= FILE_NUMBER_MIN) {
        *file = r;
        return 0;
    }
    if (r == -62) return MON_ERR_FILE_ALREADY_EXISTS;
    if (r == -46) return MON_ERR_NO_SUCH_FILE_NAME;
    /* The file already open on this terminal: LIST-USERS ,QLU:TEMP after COPY-FILE TERMINAL,QLU:TEMP had left it open
     * for read gave FILE ALREADY OPEN (lane 2, SYSTEM, MON lane low boot 23, WSL ~/mlow-keep/b23-transcript.txt) */
    if (r == -54) return MON_ERR_FILE_ALREADY_OPEN;
    if (r == MON_OPEN_NO_RIGHT_BASE - MON_ERR_NOT_WRITE_ACCESS) return MON_ERR_NOT_WRITE_ACCESS;
    if (why && why_max) snprintf(why, why_max, "an output file whose open answers %d", r);
    return -1;
}

/* The lines of a listing written to the output file with even parity, and the file closed. 0, the code of the refusal,
 * or -1 with why set. The lines were made before the open: whether a listing that takes in the file it is written to
 * has it, when it is new, was not measured. */
static int output_write(const char* out, const MonCommandLines* lines, char* why, size_t why_max) {
    int file = 0;
    int r;
    if (lines->no_memory) {
        (void)no(why, why_max, "no memory for the listing");
        return -1;
    }
    r = output_open(out, &file, why, why_max);
    if (r != 0) return r;
    OpenFileEntry* entry = mon_file_table_get(file);
    size_t done = 0;
    (void)mon_parity_add_buf((uint8_t*)lines->buf, lines->n);
    if (lines->n) done = mon_file_host_write(entry, (const uint8_t*)lines->buf, lines->n);
    entry->current_position += (uint32_t)done;
    mon_file_note_write(entry);
    (void)mon_file_close(file);
    if (done == lines->n) return 0;
    (void)no(why, why_max, "the host did not take the whole listing");
    return -1;
}

static void upper(const char* s, char* out, size_t size) {
    size_t k = 0;
    for (; s[k] && k + 1u < size; k++) out[k] = (char)toupper((unsigned char)s[k]);
    out[k] = '\0';
}

/* ---- The commands ---- */

static int run_cc(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)f; (void)text; (void)why; (void)why_max;
    mon_command_put_text("\r\n"); /* CC and CC X Y */
    return MON_COMMAND_DONE;
}

/* CC, the comment command, from an ND-100 program's 70B: CC <Cob-Gen> CC (the text COB-GEN-C00
 * gives), CC alone and CC HELLO printed nothing and came back at P+1 with A D T X as loaded
 * (nd-lang probe MONQW, lane 2). The rest of the line is not looked at. */
static int cc_from_program(const char* params, char* why, size_t why_max) {
    (void)params; (void)why; (void)why_max;
    return MON_COMMAND_DONE;
}

static int run_datcl(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)f; (void)text; (void)why; (void)why_max;
    mon_command_print_date();     /* DATCL and DATCL X */
    return MON_COMMAND_DONE;
}

/* DATCL through 70B from an ND-100 program (nd-lang probe MPBJ case 01, lane 2, SYSTEM; NEW-SYSTEM gives the
 * line DATCL after "Time according to Sintran: "): the date line with no CR LF before or after it, back at P+1
 * with D T X as loaded. Parameters after DATCL were not measured from a program and stop by name. */
static int datcl_from_program(const char* params, char* why, size_t why_max) {
    if (params && params[strspn(params, " ")] != '\0')
        return no(why, why_max, "DATCL from an ND-100 program with a parameter (not measured)");
    mon_command_print_date_no_end();
    return MON_COMMAND_DONE;
}

static int run_create_file(const Fields* f, const char* text, char* why, size_t why_max) {
    const char* name = field(f, 0);
    const char* pages = field(f, 1);
    char spec[FIELD_MAX], mwhy[1200];
    const char* me = mon_config_get_current_user();
    SintranFileName fn;
    int r;
    (void)text;
    /* in a MODE job a page count that is not there is no number (MP1, MP5, MP8: NOT DECIMAL NUMBER, nothing made),
     * where an empty answer at the prompt is 0 */
    if (mon_mode_running() && f->n < 2) return refuse(MON_ERR_NOT_DECIMAL);
    /* the page count is looked at before the name (CREATE-FILE , and then a word; "" and a word). It is converted as
     * CLPAR's I? (045361B-045656B) with decimal the default: 5B octal, 9B NOT OCTAL NUMBER, 12X NOT DECIMAL NUMBER, -3
     * a number (lane 2, NDInsight S3CP-PARSER/TEST-VECTORS.md V32-V35); empty is 0. */
    S3cpOut count;
    if (s3cp_clpar_number(pages, 'D', &count) != S3CP_OK) return refuse(count.err);
    if (name[0] == '\0') return no(why, why_max, "CREATE-FILE with an empty file name");
    /* SYS(USER)."NAME:TYPE": a file on another system. Lane 2 took it as one (FILE-ACCESS REENTRANT SEGMENTS NOT
     * LOADED there, nd-lang docs/measurements/cosmos-user-commands-lane2-2026-12-09.md section 2); not built here. */
    if (mon_command_is_remote_name(name))
        return no(why, why_max, "CREATE-FILE of a file on another system: not built (COSMOS remote file access)");
    if (name[0] == '"') {
        if (name[1] == '"') return no(why, why_max, "CREATE-FILE with an empty name in quotes");
        return refuse(MON_ERR_ILLEGAL_CHARACTER);
    }
    /* CQ7: made CQ7:DATA, CQ8:DATA;0 made CQ8:DATA */
    snprintf(spec, sizeof spec, "%s", name);
    {
        const size_t n = strlen(spec);
        if (n > 1u && spec[n - 1u] == ':') spec[n - 1u] = '\0';
        else if (n > 2u && strcmp(spec + n - 2u, ";0") == 0) spec[n - 2u] = '\0';
    }
    r = check_name(spec, &fn, why, why_max);
    if (r == MON_NAME_NOT_MEASURED) return MON_COMMAND_NOT_SUPPORTED;
    if (r) return refuse((uint32_t)r);
    if (fn.version > 1u) /* CFE:DATA;2 made versions 2 and 1 */
        return no(why, why_max, "CREATE-FILE with a version above 1 (the host keeps one version)");
    if (!me || !me[0]) return no(why, why_max, "no logged-in user is set");
    if (fn.user[0] && !mon_config_get_user_index(fn.user, NULL, NULL))
        return refuse(MON_ERR_NO_SUCH_USER_MAIN);
    /* (ZZ1), a user with no pages reserved: NO SPACE IN DEFAULT DIRECTORIES. Another user's directory otherwise
     * goes by the caller's tier there, in the routine 70B uses too (mon_command_create_as). */
    if (fn.user[0] && strcasecmp(fn.user, me) != 0 && mon_config_user_has_no_pages(fn.user))
        return refuse(MON_ERR_NO_SPACE_DEFAULT_DIR);
    if (!fn.type[0]) snprintf(fn.type, sizeof fn.type, "DATA");
    r = mon_command_create_as(fn.user, fn.name, fn.type, (uint32_t)count.value, mwhy, sizeof mwhy);
    if (r == 0) return MON_COMMAND_DONE;
    if (r == MON_ERR_NOT_DIRECTORY_ACCESS)
        return refuse(MON_ERR_NOT_DIRECTORY_ACCESS);
    if (r == MON_FILE_CREATE_EXISTS) return refuse(MON_ERR_FILE_ALREADY_EXISTS);
    /* every entry of the user's object blocks used: lane 2, the 257th file of SYSTEM with one block (nd-lang
     * docs/measurements/user-file-limit-2026-12-18.md) */
    if (r == MON_FILE_CREATE_TOO_MANY) return refuse(077);
    if (r == MON_ERR_NO_MORE_PAGES) return refuse(MON_ERR_NO_MORE_PAGES); /* 99999 pages */
    if (r == MON_ERR_NO_CONTIGUOUS_SPACE) return refuse(MON_ERR_NO_CONTIGUOUS_SPACE); /* -3 (V35) */
    return no(why, why_max, mwhy);
}

/* SINTRAN's text for an answer of the file layer, when the command was seen to print it. */
/* The door of the program command being carried out: every caller looks the command up with mon_command_at_door
 * just before it calls the function it gives, so this is the door of that call. A command whose answers were
 * measured from one kind of program only reads it (RENAME-FILE, EXPAND-FILE: a file not there, from an ND-500
 * program, probe M9E). */
static unsigned s_door_now;

static int print_measured(int r, const int* seen, const char* what, char* why, size_t why_max) {
    for (; *seen; seen++) {
        if (*seen == r) return refuse((uint32_t)r);
    }
    if (why && why_max) snprintf(why, why_max, "%s answer %d has no measured text", what, r);
    return MON_COMMAND_NOT_SUPPORTED;
}

static int run_delete_file(const Fields* f, const char* text, char* why, size_t why_max) {
    /* 026B, 045B, 046B, 073B: (PACK-T:SYSTEM)X:DATA, (R)X:DATA, (PACK-ONE:NOSUCH)X:DATA, (RT)X:DATA with RT
     * holding no pages (lane 2, SYSTEM: nd-lang docs/measurements/short-names-lane2-2026-12-19.md sections 2, 5) */
    static const int seen[] = {MON_ERR_DIRECTORY_NOT_ENTERED, 045, 046, MON_ERR_NO_SPACE_DEFAULT_DIR, MON_ERR_ILLEGAL_CHARACTER, MON_ERR_NO_SUCH_USER_MAIN,
                               MON_ERR_NOT_DIRECTORY_ACCESS, MON_ERR_NO_SUCH_FILE_NAME,
                               MON_ERR_AMBIGUOUS_FILE_NAME, MON_ERR_NO_SUCH_FILE_VERSION,
                               /* FILE ALREADY OPEN: a file connected as 102 (nd-lang
                                * docs/measurements/moncall-54b-nd100-2026-12-09.md) */
                               MON_ERR_FILE_ALREADY_OPEN, 0};
    const char* name = field(f, 0);
    int r;
    (void)text;
    /* an empty answer, "DELETE-FILE ," */
    if (name[0] == '\0') return refuse(MON_ERR_NO_SUCH_FILE_NAME);
    /* SYS(USER).NAME:TYPE: a file on another system, as lane 2 took it (the measurement named at run_create_file) */
    if (mon_command_is_remote_name(name))
        return no(why, why_max, "DELETE-FILE of a file on another system: not built (COSMOS remote file access)");
    if (name[0] == '"') return refuse(MON_ERR_ILLEGAL_CHARACTER);
    r = mon_file_delete(name, why, why_max);
    if (r == 0) return MON_COMMAND_DONE;
    if (r == MON_FILE_DELETE_STOP) return MON_COMMAND_NOT_SUPPORTED;
    return print_measured(r, seen, "DELETE-FILE", why, why_max);
}

/* SET-TEMPORARY-FILE: the same S3FS body as MON 233B (L07 carve, NDInsight tools/sintran-segment-carver/
 * versions/L-VSX-500/re/mon-analysis/233B-SetTemporaryFile/README.md); the prompt FILE NAME: is the text at
 * DFNAM that body asks with. Lane 2 (nd-lang docs/measurements/set-temporary-file-lane2-2026-12-13.md,
 * STF1/STF2): nothing printed on success; 103B for a file with a type already, 056B, 047B, 021B. */
static int run_set_temporary_file(const Fields* f, const char* text, char* why, size_t why_max) {
    static const int seen[] = {MON_ERR_ILLEGAL_CHARACTER, MON_ERR_NO_SUCH_USER_MAIN, MON_ERR_NO_SUCH_FILE_NAME,
                               MON_ERR_FILE_TYPE_DEFINED, 0};
    const char* name = field(f, 0);
    int r;
    (void)text;
    if (name[0] == '\0') return no(why, why_max, "SET-TEMPORARY-FILE with an empty file name: not measured");
    if (mon_command_is_remote_name(name))
        return no(why, why_max, "SET-TEMPORARY-FILE of a file on another system: not measured");
    if (name[0] == '"') return no(why, why_max, "SET-TEMPORARY-FILE with a name in quotes: not measured");
    r = mon_file_set_temporary(name, why, why_max);
    if (r == 0) return MON_COMMAND_DONE;
    if (r == MON_FILE_DELETE_STOP) return MON_COMMAND_NOT_SUPPORTED;
    return print_measured(r, seen, "SET-TEMPORARY-FILE", why, why_max);
}

/* SET-TEMPORARY-FILE through 70B from an ND-100 program (210636C00-IN-EN and COS-BAS-IN-E04 give
 * SET-TEMPORARY-FILE "(SYSTEM)TEMP-FILE-36D:TEMP"). Lane 2, SYSTEM, a background program (nd-lang probe MPAE,
 * docs/measurements/round22-lane2-2026-12-13.md section 2):
 *   "(SYSTEM)MPAE:BRF" and "MPAE:MAC", files that are there: CR LF, FILE ALREADY EXISTS, CR LF;
 *   "(SYSTEM)TEMP-FILE-MPAE:TEMP", no such file: nothing printed, and the file was there afterwards with 0 pages
 *     and the indexed bit set (ndtool --stat on the pack) - the body's GCFIL made it and step 7 marked it
 *     (L07 carve, NDInsight mon-analysis/233B-SetTemporaryFile/README.md section 2; mon_file_set_temporary_new);
 *   M5MACIMG:DATA, not in quotes, a file with a type: CR LF, FILE TYPE ALREADY DEFINED, CR LF;
 *   MOZW1:DATA, not in quotes, no such file (probe MOZW): CR LF, NO SUCH FILE NAME, CR LF.
 * Each came back at P+1 with A D T X as loaded. A comma as the separator after the command word
 * (SET-TEMPORARY-FILE,"(SYSTEM)INSTALL-ADA:TEMP", the line of ADA-INST-DD-A00; nd-lang probe MPBR case 03,
 * docs/measurements/lane-b-round7-2026-12-14.md section 4): the same as a space, no such file: nothing
 * printed, P+1, A D T X as loaded, the file there afterwards. Not measured, so stopped by name: a name not in
 * quotes that is marked (nothing above shows what a program then sees), and a name in quotes with something
 * after it. */
static int set_temporary_from_program(const char* params, char* why, size_t why_max) {
    char name[FIELD_MAX];
    const char* p = params ? params : "";
    size_t n = 0;
    int r;
    while (*p == ' ') p++;
    if (*p == ',' && p[1] == '"') {
        /* the one separator after the command word before a name in quotes (MPBR 03; M99: the code that takes
         * it is not read, and a comma before a name not in quotes was not measured, so that one still stops) */
        p++;
    }
    if (*p != '"') {
        Fields f;
        memset(&f, 0, sizeof f);
        if (cut(p, &f) != 0 || f.n != 1)
            return no(why, why_max, "SET-TEMPORARY-FILE through 70B with other than one file name (not measured)");
        r = mon_file_find_for_temporary(field(&f, 0), why, why_max);
        if (r == 0)
            return no(why, why_max, "SET-TEMPORARY-FILE through 70B of a file not in quotes that can be marked "
                                    "(not measured)");
        if (r == MON_FILE_DELETE_STOP) return MON_COMMAND_NOT_SUPPORTED;
        if (r == MON_ERR_NO_SUCH_FILE_NAME || r == MON_ERR_FILE_TYPE_DEFINED) return refuse((uint32_t)r);
        return no(why, why_max, "SET-TEMPORARY-FILE through 70B: an answer not measured from a program");
    }
    p++;
    while (*p && *p != '"') {
        if (n + 1u >= sizeof name) return no(why, why_max, "SET-TEMPORARY-FILE through 70B: a name this long");
        name[n++] = (char)toupper((unsigned char)*p++);
    }
    name[n] = '\0';
    if (*p != '"') return no(why, why_max, "SET-TEMPORARY-FILE through 70B with no closing quote (not measured)");
    p++;
    while (*p == ' ') p++;
    if (*p) return no(why, why_max, "SET-TEMPORARY-FILE through 70B with more after the quoted name (not measured)");
    r = mon_file_set_temporary_new(name, why, why_max);
    if (r == 0) return MON_COMMAND_DONE;
    if (r == MON_FILE_CREATE_EXISTS) return refuse(MON_ERR_FILE_ALREADY_EXISTS);
    if (r == MON_FILE_DELETE_STOP) return MON_COMMAND_NOT_SUPPORTED;
    return no(why, why_max, "SET-TEMPORARY-FILE through 70B: an answer not measured from a program");
}

/* ENTER-DIRECTORY <directory name>,<device name>,<unit> (nd-lang docs/entered-directories-2026-12-18.md): the disc
 * the host has mounted in that unit becomes an entered directory. Measured on lane 2 as SYSTEM (nd-lang
 * docs/measurements/core-round29-2026-12-14.md section 4, command files FLE1 and FLE2): ",FLOPPY-DISC-1,0" with the
 * floppy 210518C03-SW-01D in unit 0 printed nothing and entered it under its own name; "FLOPPY-1,FLOPPY-DISC-1,0"
 * DIRECTORY NOT ON SPECIFIED UNIT; unit 7 NO SUCH LOGICAL UNIT; "NO-SUCH-DEVICE" NO SUCH DEVICE NAME; a unit in use
 * UNIT OCCUPIED, as CR LF, the text, CR LF (initial-command-fails-lane2-2026-12-10.md). Which of these answers
 * applies is the host's: it knows its drives and what is in them. */
static int run_enter_directory(const Fields* f, const char* text, char* why, size_t why_max) {
    const char* name = field(f, 0);
    const char* device = field(f, 1);
    const char* unit_text = field(f, 2);
    MonDirectoryInfo d;
    long unit = 0;
    (void)text;
    /* Measured with all three parameters given; the questions SINTRAN asks for a missing one were not. */
    if (f->n != 3 || device[0] == '\0' || unit_text[0] == '\0')
        return no(why, why_max, "ENTER-DIRECTORY without a directory name, device name and unit: not measured");
    for (const char* p = unit_text; *p; p++) {
        if (*p < '0' || *p > '9' || unit > 1000)
            return no(why, why_max, "ENTER-DIRECTORY with a unit that is not a decimal number: not measured");
        unit = unit * 10 + (*p - '0');
    }
    const int r = mon_hf_enter_dir(name, device, (int)unit, &d);
    if (r < 0) return no(why, why_max, "ENTER-DIRECTORY: the host has no discs to enter (no enter_dir)");
    if (r > 0) return refuse((uint32_t)r);
    return MON_COMMAND_DONE;
}

/* ENTER-DIRECTORY through 70B from an ND-100 program (the UE installer, UE-INSTAL-EN-C02:COM line 1799:
 * "<dir>,FLOPPY-DISC-1,0"). nd-lang probe MUE1 case 05 on lane 2, SYSTEM (docs/measurements/
 * ue-installer-commands-lane2-2026-12-21.md section 1): the floppy entered, nothing printed, P+1 with D T X as
 * loaded. The disc comes from the host as at the @ prompt (run_enter_directory). The installer handles the
 * codes 28, 32, 121 and 132 after it; no error answer was measured through 70B, so each stops by name (BUGS
 * M177), as does any form the @ prompt stops. */
static int enter_directory_from_program(const char *params, char *why, size_t why_max)
{
    Fields f;
    MonDirectoryInfo d;
    long unit = 0;
    memset(&f, 0, sizeof f);
    if (cut(params ? params : "", &f) != 0 || f.n != 3 || field(&f, 1)[0] == '\0' ||
        field(&f, 2)[0] == '\0')
        return no(why, why_max,
                  "ENTER-DIRECTORY through 70B without a directory name, device name and unit: "
                  "not measured");
    for (const char *p = field(&f, 2); *p; p++)
    {
        if (*p < '0' || *p > '9' || unit > 1000)
            return no(why, why_max,
                      "ENTER-DIRECTORY through 70B with a unit that is not a decimal number");
        unit = unit * 10 + (*p - '0');
    }
    const int r = mon_hf_enter_dir(field(&f, 0), field(&f, 1), (int)unit, &d);
    if (r < 0)
        return no(why, why_max, "ENTER-DIRECTORY: the host has no discs to enter (no enter_dir)");
    if (r > 0)
    {
        (void)snprintf(why, why_max,
                       "ENTER-DIRECTORY through 70B answered %03oB: no error answer was measured "
                       "through 70B",
                       (unsigned)r);
        return MON_COMMAND_NOT_SUPPORTED;
    }
    return MON_COMMAND_DONE;
}

/* An open file in one session's table whose host path is under folder. */
static bool session_has_file_under(const MonSession* s, const char* folder, size_t n) {
    for (int i = 0; i < FILE_TABLE_SIZE; i++) {
        const OpenFileEntry* e = &s->open_files[i];
        if (e->in_use && e->host_file && strncmp(e->host_path, folder, n) == 0 &&
            (e->host_path[n] == '/' || e->host_path[n] == '\\'))
            return true;
    }
    return false;
}

/* An open file of any session (the session list, and the session served when it is off the list) whose host
 * path is under folder (the host_root of an entered directory). */
static bool files_open_under(const char* folder) {
    const size_t n = strlen(folder);
    if (session_has_file_under(mon_session(), folder, n)) return true;
    for (const MonSession* s = mon_system()->sessions; s; s = s->next)
        if (session_has_file_under(s, folder, n)) return true;
    return false;
}

/* RELEASE-DIRECTORY: lane 2, LANE2 (nd-lang docs/measurements/ranked-70b-commands-lane2-2026-12-13.md,
 * command file RNK1) and as SYSTEM (nd-lang docs/measurements/moncall-334b-237b-nd100-2026-12-10.md
 * section 5): a name that is not entered printed a blank line and DIRECTORY NOT ENTERED (026B); no name
 * asked DIRECTORY NAME: . PACK, PACK-ONE and an empty answer gave FILES OPEN ON THIS DIRECTORY there,
 * with files of SYSTEM open; a directory with no file open was not measured, so an entered one stops
 * by name. */
static int run_release_directory(const Fields* f, const char* text, char* why, size_t why_max) {
    const char* name = field(f, 0);
    MonDirectoryInfo d;
    (void)text;
    if (f->n != 1 || name[0] == '\0')
        return no(why, why_max, "RELEASE-DIRECTORY without one directory name: not measured");
    const int n = mon_hf_dir_count();
    if (n < 0) return no(why, why_max, "RELEASE-DIRECTORY: the host cannot list the directories");
    for (int i = 0; i < n; i++) {
        if (mon_hf_dir_entry(i, &d) != 0) return no(why, why_max, "RELEASE-DIRECTORY: a directory entry not read");
        if (strcmp(d.name, name) != 0) continue;
        /* The main directory (index 0, the system's pack): lane 2 printed FILES OPEN ON THIS DIRECTORY
         * (041B) as SYSTEM and as LANE2 right after log-in, with none of the user's own files open (nd-lang
         * command file RLD1, docs/measurements/round19-lane2-2026-12-13.md section 4): SINTRAN III's own
         * files there are open while it runs. Another entered directory was not measured. */
        if (i == 0) return refuse(041);
        /* Another entered directory with no file open on it: lane 2 printed nothing and the floppy was gone from
         * LIST-DIRECTORIES-ENTERED (nd-lang core-round29-2026-12-14.md section 4, FLE1 and FLE2). With a file open
         * on it: not measured. */
        if (d.host_root[0] != '\0' && files_open_under(d.host_root))
            return no(why, why_max, "RELEASE-DIRECTORY of an entered directory with a file open on it: not measured");
        if (mon_hf_release_dir(d.index) != 0)
            return no(why, why_max, "RELEASE-DIRECTORY: the host could not release the directory");
        return MON_COMMAND_DONE;
    }
    return refuse(MON_ERR_DIRECTORY_NOT_ENTERED);
}

static int list_dirs_from_program(const char* params, char* why, size_t why_max);

/* LIST-DIRECTORIES-ENTERED <directory name>,<output file> at @: what lane 2 printed there (MON lane low boot 4, SYSTEM,
 * ",,TERMINAL", "PACK-ONE,TERMINAL", "P--ONE,TERMINAL", "ZZNO--01D,TERMINAL" and ",(SYSTEM)MLB4-LDE:SYMB") was what
 * the same lines print through 70B, so the one body serves both. The questions for a missing parameter were not
 * measured at @. */
static int run_list_dirs(const Fields* f, const char* text, char* why, size_t why_max) {
    char line[2 * FIELD_MAX + 4];
    (void)text;
    if (f->n != 2 || field(f, 1)[0] == '\0')
        return no(why, why_max, "LIST-DIRECTORIES-ENTERED at @ with other than a directory name and an output file: not "
                                "measured");
    /* the 70B body takes the comma that ends the command word first */
    snprintf(line, sizeof line, ",%s,%s", field(f, 0), field(f, 1));
    return list_dirs_from_program(line, why, why_max);
}

/* RELEASE-DIRECTORY through 70B from an ND-100 program (INSTALL-GAMES-NO gives "RELEASE-DIRECTORY ND-10624A").
 * Lane 2, SYSTEM (nd-lang probe MPAZ case 02, docs/measurements/round31-lane2-2026-12-14.md): a directory that is
 * not entered printed CR LF, DIRECTORY NOT ENTERED, CR LF, as at the @ prompt, and came back at P+1 with A D T X
 * as loaded. No name asks DIRECTORY NAME: (probe RLDN, below). An entered directory by its short name: RG text 72,
 * below. More than one parameter stops by name. */
static int release_directory_from_program(const char* params, char* why, size_t why_max) {
    Fields f;
    char caps[FIELD_MAX * 2];
    size_t i = 0;
    MonDirectoryInfo d;
    memset(&f, 0, sizeof f);
    for (const char* q = params ? params : ""; *q; q++) {
        if (i + 1u >= sizeof caps) return no(why, why_max, "RELEASE-DIRECTORY with a parameter text this long");
        caps[i++] = (char)toupper((unsigned char)*q);
    }
    caps[i] = '\0';
    if (cut(caps, &f) != 0 || f.n > 1)
        return no(why, why_max,
                  "RELEASE-DIRECTORY through 70B with more than one parameter (not measured)");
    if (f.n == 0 || f.f[0][0] == '\0')
    {
        /* no name, with a blank after the command word or without (UE-INST-C07 gives "RELEASE-DIRECTORY "): lane 2,
         * SYSTEM (nd-lang probe RLDN, docs/measurements/test-system-layout-2026-12-13.md round 28) asked DIRECTORY
         * NAME: at the terminal, as at the @ prompt; the answer is the name (command_ask, mon_command.c), an empty
         * one mon_command_empty_answer_nd100 below */
        snprintf(why, why_max, "%s", "DIRECTORY NAME: ");
        return MON_COMMAND_ASK;
    }
    /* The name, whole or short, as SINTRAN looks up an entered directory (mon_directory_find, COMPS). RG text 72
     * (nd-lang probes RLDA and RLDB, MON lane low boot 3, lane 2 as SYSTEM): with 210193C02-EN-01D entered on
     * FLOPPY-DISC-1 unit 0 and no file open on it, "RELEASE-DIRECTORY 210193C-EN-01D" printed nothing, came back at P+1
     * with A D T X as loaded, and the floppy was gone from LIST-DIRECTORIES-ENTERED; the whole name after that gave
     * DIRECTORY NOT ENTERED. The main directory, a name that fits two, and a directory with a file open on it were not
     * measured from a program and stop by name. */
    const int found = mon_directory_find(f.f[0], &d);
    if (found == 026) return refuse(MON_ERR_DIRECTORY_NOT_ENTERED);
    if (found == 027)
        return no(why, why_max, "RELEASE-DIRECTORY through 70B with a short name that fits two directories: not measured");
    if (found != 0) return no(why, why_max, "RELEASE-DIRECTORY: the host cannot list the directories");
    if (d.index == 0 || d.is_main)
        return no(why, why_max, "RELEASE-DIRECTORY through 70B of the main directory: not measured");
    if (d.host_root[0] != '\0' && files_open_under(d.host_root))
        return no(why, why_max, "RELEASE-DIRECTORY through 70B of a directory with a file open on it: not measured");
    if (mon_hf_release_dir(d.index) != 0)
        return no(why, why_max, "RELEASE-DIRECTORY: the host could not release the directory");
    return MON_COMMAND_DONE;
}

/* ENABLE-TERMINATION-HANDLING (S3CP ENTRM 076450B, A := 1) and DISABLE-TERMINATION-HANDLING (DITRM
 * 076452B, A := 0, then the same body from 076453B; L07 carve NDInsight re/segments-ref/003-S3CP).
 * Measured on lane 2 as LANE2 and as SYSTEM (nd-lang command files TSL2 and TSL3,
 * docs/measurements/round19-lane2-2026-12-13.md section 5):
 *   - no parameter: RT OR BACKGROUND? ; an empty answer, or a first parameter that is not B, BACKGROUND, R or
 *     RT (XYZ, an empty one before a comma), printed an empty line and nothing else, with no second question;
 *   - BACKGROUND (or B) without a terminal: TERMINAL NUMBER: ; an empty answer is the own terminal;
 *   - B or BACKGROUND of the own terminal (1, or empty): NO TERMINATION DEFINED! (both users), also for DISABLE;
 *   - not SYSTEM: R or RT, and BACKGROUND of terminal 9999, YOU ARE NOT AUTHORIZED TO DO THIS (the manual's
 *     rule 1: only SYSTEM for terminals other than the own);
 *   - SYSTEM: RT,1 NO TERMINATION DEFINED!, BACKGROUND,9999 NO BACKGROUND PROGRAM DEFINED! (no empty line before).
 * The third parameter (U or F) was never asked. With nothing defined, ENABLE-TERMINATION-HANDLING,B,,, (the UE
 * installer's line) printed NO TERMINATION DEFINED! as B,, does (nd-lang command file TRM2,
 * docs/measurements/termination-handling-lane2-2026-12-20.md). After DEFINE-TERMINATION-HANDLING,B,LIST-FILES HELLO,
 * ENABLE of the own terminal (TRM2), each line with an empty line before it and after the last:
 *   - ,B,,, and B,, : USER-BREAK TERMINATION ENABLED, FATAL-ERROR TERMINATION ENABLED;
 *   - B,,U: USER-BREAK TERMINATION ENABLED; B,,F: FATAL-ERROR TERMINATION ENABLED; typed at @, BACKGROUND,,USER-BREAK
 *     and BACKGROUND,,US as U, BACKGROUND,,FATAL-ERROR as F (boot 627, row MHR-RTWS0).
 * Lane 2 boot 690 (row MHR-ETHN, SYSTEM on terminal 1, nobody on terminal 36), each with USER-BREAK or FATAL-ERROR:
 *   - a terminal number with D at the end is decimal: 1D is the own terminal, as 1 is;
 *   - nothing defined: 1D and 36D printed NO TERMINATION DEFINED! as the own terminal does;
 *   - defined: 3777D (no terminal) printed NO BACKGROUND PROGRAM DEFINED! with no empty line before;
 *   - defined: DISABLE of the own terminal printed a DISABLED line for each kind named (U, F, or both when empty),
 *     whether it was on or not, and turned them off;
 *   - defined: 36 and 36D printed USER-BREAK TERMINATION ENABLED; where SINTRAN keeps that for a terminal with no
 *     session is not modelled, so they stop by name (BUGS M256).
 * Other forms (other abbreviations, a terminal in use by another user, a number that is not decimal, RT with a
 * termination defined, DISABLE with fewer than three parameters, another third parameter) stop by name. */
static bool decimal(const char* s, long* value);
static bool decimal_or_d(const char* s, long* value);

static int termination_kind(const char* t) {
    if (strcasecmp(t, "B") == 0 || strcasecmp(t, "BACKGROUND") == 0) return 1;
    if (strcasecmp(t, "R") == 0 || strcasecmp(t, "RT") == 0) return 2;
    if (t[0] != '\0' && (strncasecmp("BACKGROUND", t, strlen(t)) == 0 || strncasecmp("RT", t, strlen(t)) == 0))
        return -1; /* another abbreviation: not measured */
    return 0;
}

static int termination_before_ask(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)text;
    if (f->n < 1) return MON_COMMAND_ASK;
    const int k = termination_kind(field(f, 0));
    if (k < 0) return no(why, why_max, "TERMINATION-HANDLING with this abbreviation of RT or BACKGROUND: not measured");
    if (k == 0) {
        mon_command_put_text("\r\n");
        return MON_COMMAND_DONE;
    }
    return MON_COMMAND_ASK;
}

/* The bits of FLBGTERM the third parameter of ENABLE-TERMINATION-HANDLING names: empty both, U user break, F fatal
 * error; 0 for anything else (not measured). USER-BREAK, US and FATAL-ERROR typed at @ as SYSTEM gave the same lines as
 * U and F (lane 2 boot 627, row MHR-RTWS0; the L07 S3CP keyword table at 037025B-037042B holds RT, BACKGROUND,
 * USER-BREAK and FATAL-ERROR, and the question at 033457B is "USER-BREAK OR FATAL-ERROR?"). Other abbreviations of
 * the two words were not measured. */
static unsigned termination_bits(const char* t) {
    if (t[0] == '\0') return 3u;
    if (strcasecmp(t, "U") == 0 || strcasecmp(t, "US") == 0 || strcasecmp(t, "USER-BREAK") == 0) return 1u;
    if (strcasecmp(t, "F") == 0 || strcasecmp(t, "FATAL-ERROR") == 0) return 2u;
    return 0u;
}

static int termination_handling(const Fields* f, const char* text, bool enable, char* why, size_t why_max) {
    const bool system = strcmp(mon_session()->user, "SYSTEM") == 0;
    const char* t = field(f, 1);
    long n = 0;
    const int done = termination_before_ask(f, text, why, why_max);
    if (done != MON_COMMAND_ASK) return done;
    const int k = termination_kind(field(f, 0));
    const unsigned bits = termination_bits(field(f, 2));
    bool extra_empty = true;   /* parameters after the third, all empty */
    for (int i = 3; i < f->n; i++)
        if (field(f, i)[0] != '\0') extra_empty = false;
    /* With nothing defined, ,B,,,, (five, the last two empty) printed NO TERMINATION DEFINED! as B,,, does (lane 2,
     * lane B 2026-12-22, probe METH, through 70B and typed at @). With a termination defined it is not measured. */
    const bool nothing_defined_own = mon_system()->term_count == 0u && f->n > 0 && termination_kind(field(f, 0)) == 1 &&
                                     t[0] == '\0' && bits != 0u;
    /* With a termination defined, ENABLE of the own terminal's background does not look at the parameters after the
     * third: BACKGROUND,,,,, (the SIBAS MODE job's line), ,B,,,, and BACKGROUND,,,,,U each printed both ENABLED lines
     * (lane 2, nd-lang command file METF, 2026-12-23). DISABLE and RT with more are not measured. */
    const bool defined_own_enable = enable && mon_system()->term_count != 0u && f->n > 0 &&
                                    termination_kind(field(f, 0)) == 1 && t[0] == '\0' && bits != 0u;
    if (f->n > 4 && !(extra_empty && nothing_defined_own) && !defined_own_enable)
        return no(why, why_max, "TERMINATION-HANDLING with more than three parameters: not measured");
    if (f->n == 4 && field(f, 3)[0] != '\0' && !defined_own_enable)
        return no(why, why_max, "TERMINATION-HANDLING with more than three parameters: not measured");
    if (f->n > 2 && bits == 0u)
        return no(why, why_max, "TERMINATION-HANDLING with a third parameter other than U or F: not measured");
    const bool own = t[0] == '\0' || (decimal_or_d(t, &n) && n == (long)mon_session()->terminal_no);
    if (t[0] != '\0' && !decimal_or_d(t, &n))
        return no(why, why_max, "TERMINATION-HANDLING with a terminal number S3CP does not read as a number: not measured");
    /* another terminal with a third parameter: only the boot 690 forms (SYSTEM, background) */
    if (f->n > 2 && !own && !(system && k == 1))
        return no(why, why_max, "TERMINATION-HANDLING with a third parameter: not measured");
    if (!system && (k == 2 || !own)) return refuse_framed(MON_ERR_NOT_AUTHORIZED);
    if (own && mon_system()->term_count == 0u) {
        mon_command_put_text("\r\n\r\nNO TERMINATION DEFINED!\r\n\r\n");
        return MON_COMMAND_DONE;
    }
    if (own) {
        if (k != 1) return no(why, why_max, "TERMINATION-HANDLING RT with a termination defined: not measured");
        if (!enable) {
            if (f->n < 3) return no(why, why_max, "DISABLE-TERMINATION-HANDLING with fewer than three parameters: not measured");
            mon_session()->bg_term = (uint16_t)(mon_session()->bg_term & ~bits);
            if (bits & 1u) mon_command_put_text("\r\nUSER-BREAK TERMINATION DISABLED\r\n");
            if (bits & 2u) mon_command_put_text("\r\nFATAL-ERROR TERMINATION DISABLED\r\n");
            mon_command_put_text("\r\n");
            return MON_COMMAND_DONE;
        }
        mon_session()->bg_term = (uint16_t)(mon_session()->bg_term | bits);
        if (bits & 1u) mon_command_put_text("\r\nUSER-BREAK TERMINATION ENABLED\r\n");
        if (bits & 2u) mon_command_put_text("\r\nFATAL-ERROR TERMINATION ENABLED\r\n");
        mon_command_put_text("\r\n");
        return MON_COMMAND_DONE;
    }
    const bool defined = mon_system()->term_count != 0u;
    if (k == 1) {
        for (MonSession* o = mon_system()->sessions; o; o = o->next)
            if ((long)o->terminal_no == n) return no(why, why_max, "TERMINATION-HANDLING by SYSTEM of another user's terminal: not measured");
        if (n > 0 && n <= 03777 && is_terminal((uint32_t)n)) {
            if (defined || !enable || f->n < 3)
                return no(why, why_max, "TERMINATION-HANDLING by SYSTEM of a terminal nobody uses: not modelled"); /* BUGS M256 */
            mon_command_put_text("\r\n\r\nNO TERMINATION DEFINED!\r\n\r\n");   /* 36D, boot 690 */
            return MON_COMMAND_DONE;
        }
        /* no terminal: 9999 with nothing defined and no third parameter (TSL3), 3777D,USER-BREAK with one defined
         * (boot 690); the other two forms are not measured */
        if (defined != (f->n > 2) || !enable)
            return no(why, why_max, "TERMINATION-HANDLING by SYSTEM of no terminal in this form: not measured");
        mon_command_put_text("NO BACKGROUND PROGRAM DEFINED!\r\n\r\n");
        return MON_COMMAND_DONE;
    }
    return no(why, why_max, "TERMINATION-HANDLING RT by SYSTEM of another terminal: not measured");
}

static int run_enable_termination(const Fields* f, const char* text, char* why, size_t why_max) {
    return termination_handling(f, text, true, why, why_max);
}

static int run_disable_termination(const Fields* f, const char* text, char* why, size_t why_max) {
    return termination_handling(f, text, false, why, why_max);
}

/* DEFINE-TERMINATION-HANDLING <RT or background>,<RT name or command string> (S3CP DEFTE 076206B) and
 * NEXT-TERMINATION-COMMAND <command string> (NTERM 076175B), as SYSTEM at the @ prompt on lane 2 (nd-lang command
 * files TRM1 and TRM2, docs/measurements/termination-handling-lane2-2026-12-20.md). The command string is the rest
 * of the line, spaces and all (LIST-FILES HELLO, UE-INSTALL-C ?/CONT):
 *   - no parameter: RT OR BACKGROUND? ; an answer that is not RT or background printed an empty line;
 *   - XYZ,LIST-FILES HELLO: an empty line, nothing defined;
 *   - B, with nothing defined: an empty line, nothing defined; RT, the same;
 *   - B,<command> or ,B,<command>: an empty line; LIST-TERMINATION-HANDLING then listed the command alone;
 *   - NEXT-TERMINATION-COMMAND <command>: an empty line; the listing then held both lines, in order;
 *   - RT,HELLO (no RT program of that name): ILLEGAL PARAMETER.
 * Stopped by name, not measured: B alone with no comma, B, with a termination defined, RT with the name of an RT
 * program, NEXT-TERMINATION-COMMAND with nothing defined or with no command, more lines or longer ones than kept. */
static int define_termination(const char *text, char *why, size_t why_max, bool quiet)
{
    char kind[FIELD_MAX];
    size_t k = 0;
    const char* p = text;
    MonSystem* const sys = mon_system();
    while (*p == ' ') p++;
    while (*p && *p != ',' && *p != ' ' && k + 1u < sizeof kind) kind[k++] = *p++;
    kind[k] = '\0';
    if (*p && *p != ',' && *p != ' ') return no(why, why_max, "DEFINE-TERMINATION-HANDLING with a first parameter this long");
    const int t = termination_kind(kind);
    if (t < 0) return no(why, why_max, "DEFINE-TERMINATION-HANDLING with this abbreviation of RT or BACKGROUND: not measured");
    if (t == 0) {
        mon_command_put_text("\r\n");
        return MON_COMMAND_DONE;
    }
    if (*p == '\0') return no(why, why_max, "DEFINE-TERMINATION-HANDLING with no comma after RT or BACKGROUND: not measured");
    p++; /* the one separator */
    if (t == 2) {
        if (*p == '\0') {
            mon_command_put_text("\r\n");
            return MON_COMMAND_DONE;
        }
        if (mon_rt_find(p) != NULL || mon_rt_table_find(p) != NULL)
            return no(why, why_max, "DEFINE-TERMINATION-HANDLING RT with an RT program: not measured");
        return refuse_framed(MON_ERR_ILLEGAL_PARAMETER);
    }
    if (*p == '\0') {
        if (sys->term_count != 0u)
            return no(why, why_max, "DEFINE-TERMINATION-HANDLING B, with a termination defined: not measured");
        mon_command_put_text("\r\n");
        return MON_COMMAND_DONE;
    }
    if (strlen(p) >= sizeof sys->term_commands[0])
        return no(why, why_max, "DEFINE-TERMINATION-HANDLING with a command this long: not measured");
    snprintf(sys->term_commands[0], sizeof sys->term_commands[0], "%s", p);
    sys->term_count = 1u;
    /* the @ prompt's empty line (TRM2); none through 70B (UEN2) */
    if (!quiet)
        mon_command_put_text("\r\n");
    return MON_COMMAND_DONE;
}

/* DEFINE-TERMINATION-HANDLING from an ND-100 program (70B): ,B,<command> only, the same routine as at @ (nd-lang
 * probe DTH, command file UEN2, docs/measurements/user-entry-16-characters-lane2-2026-12-21.md section 3):
 * ,B,NO TERMINATION DEFINED! stored the whole text after the second comma as the one command, printed nothing and
 * returned at P+1. The empty line the @ prompt prints is not printed here. ,B, with no command: RG text 69, below.
 * Every other form through 70B (RT, another first parameter) was not measured and stops by name. */
static int define_termination_from_program(const char *params, char *why, size_t why_max)
{
    char line[FIELD_MAX * 2];
    snprintf(line, sizeof line, "%s", params ? params : "");
    line[strcspn(line, "\r")] = '\0';
    const char *p = line;
    /* The separator after the name: a comma (DTH) or a space (the SIBAS installer's line; lane B MDTB, 2026-12-23:
     * "DEFINE-TERMINATION-HANDLING BACKGROUND (SYSTEM)INST-SIB-100-F02:PROG ?/CONT" defined that command) */
    if (*p != ',' && *p != ' ')
        return no(
            why, why_max,
            "DEFINE-TERMINATION-HANDLING through 70B with no separator after the name: not measured");
    p++;
    while (*p == ' ') p++;
    char kind[16];
    size_t k = 0;
    while (*p && *p != ',' && *p != ' ' && k + 1u < sizeof kind) kind[k++] = *p++;
    kind[k] = '\0';
    /* RG text 69, "DEFINE-TERMINATION-HANDLING,B," with no command (nd-lang probe TDH, MON lane low boot 3, lane 2 as
     * SYSTEM with no termination defined): P+1, nothing printed, LIST-TERMINATION-HANDLING said NO TERMINATION DEFINED!
     * before and after. With one defined (boot 4) the same, and the defined command is gone. By another user it was not
     * measured and stops by name. */
    if (termination_kind(kind) == 1 && *p == ',' && p[1] == '\0') {
        if (strcmp(mon_session()->user, "SYSTEM") != 0)
            return no(why, why_max,
                      "DEFINE-TERMINATION-HANDLING,B, through 70B by another user than SYSTEM: not measured");
        /* with one defined it is taken away (MON lane low boot 4, lane 2: LIST-TERMINATION-HANDLING then said NO
         * TERMINATION DEFINED!) */
        mon_system()->term_count = 0u;
        return MON_COMMAND_DONE;
    }
    /* B or BACKGROUND, one separator, a command: measured (DTH, MDTB); anything else stops by name */
    if (termination_kind(kind) != 1 || (*p != ',' && *p != ' ') || p[1] == '\0')
        return no(why, why_max,
                  "DEFINE-TERMINATION-HANDLING through 70B other than B or BACKGROUND and a command: not measured");
    p -= k; /* back to the kind: define_termination reads it again */
    if (strcmp(mon_session()->user, "SYSTEM") != 0)
        return no(
            why, why_max,
            "DEFINE-TERMINATION-HANDLING through 70B by another user than SYSTEM: not measured");
    return define_termination(p, why, why_max, true);
}

static int run_define_termination(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)f;
    const char* p = text ? text : "";
    while (*p == ' ') p++;
    if (*p == '\0') {
        snprintf(why, why_max, "RT OR BACKGROUND? ");
        return MON_COMMAND_ASK;
    }
    return define_termination(p, why, why_max, false);
}

static int run_next_termination(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)f;
    MonSystem* const sys = mon_system();
    const char* p = text ? text : "";
    while (*p == ' ') p++;
    if (*p == '\0') return no(why, why_max, "NEXT-TERMINATION-COMMAND with no command: not measured");
    if (sys->term_count == 0u) return no(why, why_max, "NEXT-TERMINATION-COMMAND with nothing defined: not measured");
    if (sys->term_count >= MON_TERM_COMMANDS_MAX || strlen(p) >= sizeof sys->term_commands[0])
        return no(why, why_max, "NEXT-TERMINATION-COMMAND: more termination commands, or longer ones, than kept here");
    snprintf(sys->term_commands[sys->term_count], sizeof sys->term_commands[0], "%s", p);
    sys->term_count++;
    mon_command_put_text("\r\n");
    return MON_COMMAND_DONE;
}

/* LIST-TERMINATION-HANDLING <RT or background>,<output file> at the @ prompt as SYSTEM (nd-lang command files TRM1 and
 * TRM2, docs/measurements/termination-handling-lane2-2026-12-20.md): B or RT alone asks OUTPUT FILE: ; an empty
 * answer lists on the terminal: an empty line, then NO TERMINATION DEFINED! and an empty line, or each background
 * termination command on a line of its own (RT: NO TERMINATION DEFINED!, as no RT termination is kept here). Not
 * measured, so stopped by name: no parameter, another output file, another user. */
static int list_termination_before_ask(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)text;
    /* no parameter: the question "RT OR BACKGROUND? " (MON lane low's boot 170); run_list_termination stops on the
     * answer, which was not measured */
    if (f->answered & 1u)
        return no(why, why_max, "LIST-TERMINATION-HANDLING: the answer to RT OR BACKGROUND? (not measured)");
    return MON_COMMAND_ASK;
}

static int run_list_termination(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)text;
    const MonSystem* const sys = mon_system();
    const int k = termination_kind(field(f, 0));
    if (strcmp(mon_session()->user, "SYSTEM") != 0)
        return no(why, why_max, "LIST-TERMINATION-HANDLING by another user than SYSTEM: not measured");
    if (k <= 0) return no(why, why_max, "LIST-TERMINATION-HANDLING other than RT or BACKGROUND: not measured");
    /* ,B,, (the UE installer's form) at @: empty parameters after the second are passed over (boot 170) */
    for (int i = 2; i < f->n; i++)
        if (field(f, i)[0] != '\0')
            return no(why, why_max,
                      "LIST-TERMINATION-HANDLING at the prompt with a third parameter that is not empty: not measured");
    /* OUTPUT FILE: answered with a file, BACKGROUND, nothing defined (nd-lang command files mlu and mlt, lane 2,
     * SYSTEM, 2026-12-23): a file there and a new one in quotes got the 29 bytes the 70B door writes, and an empty
     * line was printed; a file not there: NO SUCH FILE NAME and an empty line. RT to a file and a file with a
     * termination defined were not measured. */
    /* B,TERMINAL at @ with nothing defined: as the empty answer to OUTPUT FILE: (boot 170) */
    char out1[FIELD_MAX];
    upper(field(f, 1), out1, sizeof out1);
    if (strcmp(out1, "TERMINAL") == 0 && k == 1 && sys->term_count == 0u) {
        mon_command_put_text("\r\n\r\nNO TERMINATION DEFINED!\r\n\r\n");
        return MON_COMMAND_DONE;
    }
    if (field(f, 1)[0] != '\0') {
        static char text[40];
        static const char none[] = "\r\n\r\nNO TERMINATION DEFINED!\r\n";
        char out[FIELD_MAX];
        MonCommandLines lines;
        upper(field(f, 1), out, sizeof out);
        if (k != 1 || sys->term_count != 0u || strcmp(out, "TERMINAL") == 0)
            return no(why, why_max, "LIST-TERMINATION-HANDLING at the prompt to a file after RT, with a termination "
                                    "defined, or to TERMINAL: not measured");
        memcpy(text, none, sizeof none);
        memset(&lines, 0, sizeof lines);
        lines.buf = text; /* output_write adds the parity bit in place */
        lines.n = sizeof none - 1u;
        lines.cap = sizeof text;
        const int r = output_write(out, &lines, why, why_max);
        if (r == 0) {
            mon_command_put_text("\r\n");
            return MON_COMMAND_DONE;
        }
        if (r > 0) return refuse_framed((uint32_t)r);
        return MON_COMMAND_NOT_SUPPORTED;
    }
    if (k == 2 || sys->term_count == 0u) {
        mon_command_put_text("\r\n\r\nNO TERMINATION DEFINED!\r\n\r\n");
        return MON_COMMAND_DONE;
    }
    mon_command_put_text("\r\n\r\n");
    for (size_t i = 0; i < sys->term_count; i++) {
        mon_command_put_text(sys->term_commands[i]);
        mon_command_put_text("\r\n");
    }
    return MON_COMMAND_DONE;
}

/* ENABLE-TERMINATION-HANDLING through 70B from an ND-100 program (DISABLE was not measured there). Lane 2, SYSTEM, a background
 * program (nd-lang probe MOZW, docs/measurements/round19-lane2-2026-12-13.md section 9): ENABLE-TERM-HAND B,,U,
 * the line CASTLE gives, printed an empty line, another, NO TERMINATION DEFINED! and CR LF (no empty line after
 * it, as at the @ prompt), and came back at P+1 with A D T X as loaded. Only that form was measured: B or
 * BACKGROUND, the own terminal (empty), and U or nothing as the third parameter; the rest stops by name. */
static int termination_from_program(const char* params, char* why, size_t why_max) {
    char f[3][32] = {"", "", ""};
    int n = 0;
    size_t k = 0;
    const char* p = params ? params : "";
    while (*p == ' ') p++;
    if (*p == ',')
        p++; /* the comma after the command name: ENABLE-TERMINATION-HANDLING,B,,, (as DISABLE's twin below) */
    for (; *p && n < 3; p++) {
        if (*p == ',') {
            n++;
            k = 0;
            continue;
        }
        if (*p == ' ' || k + 1 >= sizeof f[0]) continue;
        f[n][k++] = (char)toupper((unsigned char)*p);
        f[n][k] = '\0';
    }
    /* Parameters after the third: empty ones were measured with nothing defined (,B,,,, through 70B, lane B probe
     * METH, 2026-12-22); one that is not empty was not. */
    while (*p == ',' || *p == ' ') p++;
    if (*p != '\0') return no(why, why_max, "TERMINATION-HANDLING through 70B with more than three parameters");
    if (termination_kind(f[0]) != 1 || f[1][0] != '\0' || (f[2][0] != '\0' && strcmp(f[2], "U") != 0))
        return no(why, why_max, "TERMINATION-HANDLING through 70B other than B,,U: not measured");
    if (mon_system()->term_count != 0u) {
        /* With a termination defined (nd-lang probe M317T through 317B, lane 2 base8, SYSTEM, MON lane low boot 18
         * 2026-12-25, bytes from ND100X_INPUT_TRACE): BACKGROUND,,, and ,B,,, and ,B,,,, each printed the two ENABLED
         * lines, the shape DISABLE gives (below), and DISABLE afterwards gave the DISABLED lines, so the flags were
         * set (ENTRM puts 1 where DITRM puts 0). Only SYSTEM and the U third parameter empty were measured. */
        if (strcmp(mon_session()->user, "SYSTEM") != 0)
            return no(why, why_max, "ENABLE-TERMINATION-HANDLING through 70B with a termination defined by another "
                                    "user than SYSTEM: not measured");
        if (f[2][0] != '\0')
            return no(why, why_max, "ENABLE-TERMINATION-HANDLING through 70B with a termination defined and U: not "
                                    "measured");
        mon_session()->bg_term = (uint16_t)(mon_session()->bg_term | 3u);
        mon_command_put_text("\r\nUSER-BREAK TERMINATION ENABLED\r\n\r\nFATAL-ERROR TERMINATION ENABLED\r\n");
        return MON_COMMAND_DONE;
    }
    mon_command_put_text("\r\n\r\nNO TERMINATION DEFINED!\r\n");
    return MON_COMMAND_DONE;
}

/* DISABLE-TERMINATION-HANDLING through 70B, or 317B (one body with 70B), from an ND-100 program: the UE installer's
 * line DISABLE-TERMINATION-HANDLING,B,,, (UE-INSTALL-C01, at "stop and do the reconfiguration"). Lane 2, SYSTEM, a
 * background program (nd-lang probe M2DTH with tools/image/lane2-commands/M2DTH.cmds, 2026-12-22), back at P+1 with
 * A D T X as loaded:
 *   - no termination defined: CR LF CR LF NO TERMINATION DEFINED! CR LF (as ENABLE gives it, above);
 *   - after DEFINE-TERMINATION-HANDLING B,@DATCL and ENABLE-TERMINATION-HANDLING B,,: CR LF USER-BREAK TERMINATION
 *     DISABLED CR LF CR LF FATAL-ERROR TERMINATION DISABLED CR LF; ENABLE ,B,,, from the same program then printed the
 *     two ENABLED lines.
 * DITRM (076452B) is ENTRM's body with 0 where ENTRM puts 1 (L07 carve, nd-lang round19-lane2-2026-12-13.md section 5),
 * so the two flags ENABLE sets (MonSession.bg_term) are cleared. Only B with the own terminal (empty) and an empty third
 * parameter was measured; the rest stops by name. */
static int disable_termination_from_program(const char* params, char* why, size_t why_max) {
    Fields f;
    const char *p = params ? params : "";
    memset(&f, 0, sizeof f);
    while (*p == ' ')
        p++;
    if (*p == ',')
        p++; /* the comma after the command name: DISABLE-TERMINATION-HANDLING,B,,, */
    if (cut(p, &f) != 0 || f.n < 3 || f.n > 4 || termination_kind(field(&f, 0)) != 1 ||
        field(&f, 1)[0] != '\0' || field(&f, 2)[0] != '\0' || (f.n == 4 && field(&f, 3)[0] != '\0'))
        return no(why, why_max, "DISABLE-TERMINATION-HANDLING through 70B other than B,,, (not measured)");
    if (strcmp(mon_session()->user, "SYSTEM") != 0)
        return no(why, why_max, "DISABLE-TERMINATION-HANDLING through 70B by another user than SYSTEM (not measured)");
    if (mon_system()->term_count == 0u) {
        mon_command_put_text("\r\n\r\nNO TERMINATION DEFINED!\r\n");
        return MON_COMMAND_DONE;
    }
    mon_session()->bg_term = (uint16_t)(mon_session()->bg_term & ~3u);
    mon_command_put_text("\r\nUSER-BREAK TERMINATION DISABLED\r\n\r\nFATAL-ERROR TERMINATION DISABLED\r\n");
    return MON_COMMAND_DONE;
}

/* LIST-TERMINATION-HANDLING <RT or BACKGROUND>,<output file> through 70B from an ND-100 program (the UE installer
 * gives 'LIST-TERMINATION-HANDLING,B,(SYSTEM)TEMP-FILE-36D:TEMP', sintranx BUGS S117). Lane 2, SYSTEM, a background
 * program (nd-lang probe MSLT, docs/measurements/list-termination-70b-lane2-2026-12-20.md), each back at P+1 with
 * A D T X as loaded:
 *   - B, BACKGROUND or RT with TERMINAL, or B with no output file: CR LF CR LF NO TERMINATION DEFINED! CR LF on the
 *     terminal;
 *   - B with a file ("MSLT1:DATA" new, MSLT1:DATA and (SYSTEM)TEMP-FILE-36D:TEMP there): nothing printed, the file
 *     then held those 29 bytes with even parity;
 *   - B with (SYSTEM)NOSUCH:DATA: CR LF NO SUCH FILE NAME CR LF.
 * Through 317B with spaces between the parameters, as SIBAS's installer INST-SIB-100-F02 gives it (nd-lang probe
 * MSLU, lane 2, 2026-12-23): BACKGROUND (SYSTEM)TEMP-FILE-36D:TEMP and B "MSLU1:DATA" wrote the same 29 bytes and
 * printed nothing, BACKGROUND TERMINAL printed the terminal text, BACKGROUND (SYSTEM)NOSUCH:DATA and
 * ,BACKGROUND,MSLU2:DATA (not there) NO SUCH FILE NAME. BACKGROUND alone asked OUTPUT FILE: (not built).
 * All with no termination defined; with one defined (DEFINE-TERMINATION-HANDLING, above) it stops by name. Not
 * measured, so stopped by name: another user than SYSTEM, R or another abbreviation, a terminal number, RT to a
 * file, other than two parameters. */
static int list_termination_from_program(const char* params, char* why, size_t why_max) {
    static char text[40];
    static const char none[] = "\r\n\r\nNO TERMINATION DEFINED!\r\n";
    Fields f;
    char kind[FIELD_MAX], out[FIELD_MAX];
    const char* p = params ? params : "";
    if (strcmp(mon_session()->user, "SYSTEM") != 0)
        return no(why, why_max, "LIST-TERMINATION-HANDLING through 70B by another user than SYSTEM: not measured");
    const size_t defined = mon_system()->term_count;
    /* a comma or a space after the name: SIBAS's 'LIST-TERMINATION-HANDLING BACKGROUND (SYSTEM)TEMP-FILE-36D:TEMP'
     * through 317B gave what the comma form gives (nd-lang probe MSLU, lane 2, 2026-12-23) */
    /* the parameters given again after OUTPUT FILE: (command_ask) start with the first one itself */
    if (*p == ',') p++;
    memset(&f, 0, sizeof f);
    /* BACKGROUND (or B) alone asked OUTPUT FILE: through 317B (nd-lang probes MSLV and MSLW, lane 2, 2026-12-23) */
    if (cut(p, &f) == 0 && f.n == 1) {
        upper(field(&f, 0), kind, sizeof kind);
        if (strcmp(kind, "B") != 0 && strcmp(kind, "BACKGROUND") != 0)
            return no(why, why_max, "LIST-TERMINATION-HANDLING through 70B with RT alone: not measured");
        snprintf(why, why_max, "OUTPUT FILE: ");
        return MON_COMMAND_ASK;
    }
    memset(&f, 0, sizeof f);
    if (cut(p, &f) != 0 || f.n != 2)
        return no(why, why_max, "LIST-TERMINATION-HANDLING through 70B with other than RT or BACKGROUND and an output "
                                "file: not measured");
    upper(field(&f, 0), kind, sizeof kind);
    upper(field(&f, 1), out, sizeof out);
    if (strcmp(kind, "B") != 0 && strcmp(kind, "BACKGROUND") != 0 && strcmp(kind, "RT") != 0)
        return no(why, why_max, "LIST-TERMINATION-HANDLING through 70B other than B, BACKGROUND or RT: not measured");
    if (out[0] == '\0' || strcmp(out, "TERMINAL") == 0) {
        /* BACKGROUND with OUTPUT FILE: answered empty listed on the terminal (MSLV 04) */
        if (out[0] == '\0' && strcmp(kind, "RT") == 0)
            return no(why, why_max, "LIST-TERMINATION-HANDLING through 70B with no output file after RT: "
                                    "not measured");
        if (defined != 0u) {
            /* One command defined, ,B,TERMINAL through 317B (nd-lang probe M317T case 6, lane 2 base8, SYSTEM, MON
             * lane low boot 18 2026-12-25, bytes from ND100X_INPUT_TRACE): CR LF CR LF and the command, with no line
             * end after it (at the @ prompt a CR LF follows, run_list_termination). More lines, RT and the other
             * forms with a termination defined were not measured. */
            if (defined != 1u || strcmp(kind, "RT") == 0 || out[0] == '\0')
                return no(why, why_max, "LIST-TERMINATION-HANDLING through 70B with a termination defined, other "
                                        "than B,TERMINAL with one command: not measured");
            mon_command_put_text("\r\n\r\n");
            mon_command_put_text(mon_system()->term_commands[0]);
            return MON_COMMAND_DONE;
        }
        mon_command_put_text(none);
        return MON_COMMAND_DONE;
    }
    if (defined != 0u)
        return no(why, why_max, "LIST-TERMINATION-HANDLING through 70B to a file with a termination defined: the "
                                "bytes it writes there were not measured");
    if (strcmp(kind, "RT") == 0)
        return no(why, why_max, "LIST-TERMINATION-HANDLING through 70B to a file after RT: not measured");
    MonCommandLines lines;
    memcpy(text, none, sizeof none);
    memset(&lines, 0, sizeof lines);
    lines.buf = text; /* output_write adds the parity bit in place */
    lines.n = sizeof none - 1u;
    lines.cap = sizeof text;
    const int r = output_write(out, &lines, why, why_max);
    if (r == 0) return MON_COMMAND_DONE;
    if (r > 0) return refuse((uint32_t)r);
    return MON_COMMAND_NOT_SUPPORTED;
}

/* SET-LOCAL-MODE (S3CP 116000B): A := 0, MON 316B (SLRMO, the remote file access switch), back; nothing of its
 * own is printed. Lane 2 (command files TSL2, TSL3): an empty line, as SET-LOCAL-MODE X; TERMINAL-STATUS was the
 * same before and after. SET-REMOTE-MODE (115776B, the other switch value) is not built and files on other
 * systems are reached only by name here, so local mode is the only mode: there is nothing to switch. When
 * SET-REMOTE-MODE is built, this must switch it back. */
static int run_set_local_mode(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)f; (void)text; (void)why; (void)why_max;
    mon_command_put_text("\r\n");
    return MON_COMMAND_DONE;
}

/* SET-LOCAL-MODE through 70B from an ND-100 program (INSTALL-DS-D gives "SET-LOCAL-MODE"). Lane 2, SYSTEM (nd-lang
 * probe MPAZ case 01, docs/measurements/round31-lane2-2026-12-14.md): nothing printed, not even the empty line of
 * the @ prompt, and back at P+1 with A D T X as loaded. The same switch as at the prompt, so nothing to switch here
 * (run_set_local_mode). A parameter after it was not measured from a program and stops by name. */
static int set_local_mode_from_program(const char* params, char* why, size_t why_max) {
    const char* p = params ? params : "";
    while (*p == ' ') p++;
    if (*p) return no(why, why_max, "SET-LOCAL-MODE through 70B with a parameter (not measured)");
    return MON_COMMAND_DONE;
}

/* CLEAR-DEVICE <logical device no.> (S3CP 111430B; class 2, so a user other than SYSTEM gets PROTECTED COMMAND before
 * this runs: CR LF, PROTECTED COMMAND, CR LF, CR LF as LANE2, nd-lang command file M31A). Measured as SYSTEM on lane 2
 * (nd-lang command file M31B, docs/measurements/round31-lane2-2026-12-14.md): no parameter asks
 * "LOGICAL UNIT NUMBER (OCT): "; an empty answer, 3, 3B, 5 and 77 printed CR LF, ILLEGAL DEVICE, CR LF (no empty
 * line after it); 9999 CR LF, NOT OCTAL NUMBER, CR LF, CR LF; X CR LF, ILLEGAL PARAMETER, CR LF, CR LF. The manual
 * (ND-60.128.5, CLEAR-DEVICE) says it runs a clear-device IOX on the device; a device it accepts was not found on
 * lane 2, and this system has no device hardware to clear, so every other number stops by name, as do other texts
 * and more than one parameter. */
static int run_clear_device(const Fields* f, const char* text, char* why, size_t why_max) {
    const char* t = field(f, 0);
    size_t len = strlen(t);
    unsigned v = 0u;
    bool not_octal = false;
    (void)text;
    if (f->n > 1) return no(why, why_max, "CLEAR-DEVICE with more than one parameter (not measured)");
    if (len == 0u) {
        mon_command_put_text("\r\nILLEGAL DEVICE\r\n");
        return MON_COMMAND_DONE;
    }
    if (len == 1u && isalpha((unsigned char)t[0]) && toupper((unsigned char)t[0]) != 'B')
        return refuse_framed(MON_ERR_ILLEGAL_PARAMETER); /* X */
    {
        /* Letters only, more than one: HELP gave the same answer as X (lane 2, ~/insn-lane/pn/S1, 2026-12-23). Other
         * mixes of letters and digits are not measured. */
        bool letters = len > 1u;
        for (size_t k = 0; k < len && letters; k++)
            if (!isalpha((unsigned char)t[k])) letters = false;
        if (letters) return refuse_framed(MON_ERR_ILLEGAL_PARAMETER); /* HELP */
    }
    if (t[len - 1u] == 'B' || t[len - 1u] == 'b') len--;
    if (len == 0u || len > 6u) return no(why, why_max, "CLEAR-DEVICE with a parameter of this form (not measured)");
    for (size_t k = 0; k < len; k++) {
        if (t[k] < '0' || t[k] > '9')
            return no(why, why_max, "CLEAR-DEVICE with a parameter of this form (not measured)");
        if (t[k] > '7') not_octal = true;
        v = v * 8u + (unsigned)(t[k] - '0');
    }
    if (not_octal) {
        if (len != strlen(t)) return no(why, why_max, "CLEAR-DEVICE with 8 or 9 and a B after it (not measured)");
        return refuse_framed(024);   /* NOT OCTAL NUMBER, 9999 */
    }
    if (v == 3u || v == 5u || v == 077u) {
        mon_command_put_text("\r\nILLEGAL DEVICE\r\n");
        return MON_COMMAND_DONE;
    }
    return no(why, why_max, "CLEAR-DEVICE of a device other than 3, 5 and 77B (not measured; no device to clear here)");
}

/* The work of RENAME-FILE, shared with MON 232B RenameFile (owner's rule: one routine for one SINTRAN
 * operation). See mon_command_line.h. */
int mon_command_rename_file(const char* old, const char* new_name, bool* name_refused, char* why,
                            size_t why_max) {
    SintranFileName fn;
    char given[FIELD_MAX + 1], name[20] = "", type[8] = ""; /* +1: the X put before ":TYPE" */
    int r;
    *name_refused = true;
    if (new_name[0]) {
        /* Looked at before the old file: a user part, a quote, '_' and a version are 021B, also
         * when the old file is not there. ":SYMB" keeps the name. */
        if (new_name[0] == '(' || strpbrk(new_name, "\"_;")) return MON_ERR_ILLEGAL_CHARACTER;
        snprintf(given, sizeof given, "%s%s", new_name[0] == ':' ? "X" : "", new_name);
        r = check_name(given, &fn, why, why_max);
        if (r == MON_NAME_NOT_MEASURED) return MON_FILE_DELETE_STOP;
        if (r) return r;
        if (new_name[0] != ':') snprintf(name, sizeof name, "%s", fn.name);
        snprintf(type, sizeof type, "%s", fn.type);
    }
    if (old[0] == '"') return MON_ERR_ILLEGAL_CHARACTER;
    *name_refused = false;
    return mon_file_rename(old, name, type, why, why_max);
}

/* RENAME-FILE through 70B from an ND-100 program (the UE installer, UE-INSTAL-EN-C02:COM lines 963 and 1011:
 * "RENAME-FILE <a> <b>"). nd-lang probe MUE1 case 13 on lane 2, SYSTEM (docs/measurements/
 * ue-installer-commands-lane2-2026-12-21.md section 1): MUE1A:DATA MUE1B:DATA renamed the file, printed nothing,
 * P+1. The rename is the @ prompt's (mon_command_rename_file). No error answer was measured through 70B, so each
 * stops by name (BUGS M177), as do other than two parameters. */
static int rename_file_from_program(const char *params, char *why, size_t why_max)
{
    Fields f;
    bool name_refused;
    memset(&f, 0, sizeof f);
    if (cut(params ? params : "", &f) != 0 || f.n != 2 || field(&f, 0)[0] == '\0' ||
        field(&f, 1)[0] == '\0')
        return no(why, why_max, "RENAME-FILE through 70B with other than two names: not measured");
    const int r = mon_command_rename_file(field(&f, 0), field(&f, 1), &name_refused, why, why_max);
    if (r == 0)
        return MON_COMMAND_DONE;
    if (r == MON_FILE_DELETE_STOP)
        return MON_COMMAND_NOT_SUPPORTED;
    /* From an ND-500 program, the old file not there (nd-lang probe M9E case 2, lane 2, 2026-12-24): CR LF NO SUCH
     * FILE NAME CR LF, the normal return, the program went on. From an ND-100 program not measured. */
    if (r == MON_ERR_NO_SUCH_FILE_NAME && !name_refused && s_door_now == MON_DOOR_70B_ND500)
        return refuse((uint32_t)r);
    (void)snprintf(why, why_max,
                   "RENAME-FILE through 70B answered %d: no error answer was measured through 70B",
                   r);
    return MON_COMMAND_NOT_SUPPORTED;
}

/* EXPAND-FILE <file name>,<pages> through 70B from an ND-500 program. Measured only for a file that is not there
 * (nd-lang probe M9E case 3, lane 2, 2026-12-24: "EXPAND-FILE M9ENOFILE:DATA,1" printed CR LF NO SUCH FILE NAME
 * CR LF, the normal return, the program went on). Expanding a file that is there, and every other form, was not
 * measured and stops by name. */
static int expand_file_from_program(const char* params, char* why, size_t why_max) {
    Fields f;
    char path[512], ftext[200];
    memset(&f, 0, sizeof f);
    if (cut(params ? params : "", &f) != 0 || f.n != 2 || field(&f, 0)[0] == '\0' || field(&f, 1)[0] == '\0' ||
        strchr(field(&f, 0), ':') == NULL || field(&f, 0)[0] == '"' || field(&f, 0)[0] == '(')
        return no(why, why_max, "EXPAND-FILE through 70B other than NAME:TYPE,PAGES: not measured");
    if (mon_file_host_path(field(&f, 0), "DATA", path, sizeof path, ftext, sizeof ftext) == MON_ERR_NO_SUCH_FILE_NAME)
        return refuse(MON_ERR_NO_SUCH_FILE_NAME);
    return no(why, why_max, "EXPAND-FILE through 70B of a file that is there: not measured");
}

static int run_rename_file(const Fields* f, const char* text, char* why, size_t why_max) {
    static const int seen[] = {MON_ERR_ILLEGAL_CHARACTER, MON_ERR_NO_SUCH_USER_MAIN,
                               MON_ERR_NOT_DIRECTORY_ACCESS, MON_ERR_NO_SUCH_FILE_NAME,
                               MON_ERR_AMBIGUOUS_FILE_NAME, MON_ERR_TOO_LONG_PARAMETER,
                               MON_ERR_FILE_ALREADY_EXISTS, MON_ERR_FILE_ALREADY_OPEN, 0};
    bool name_refused;
    int r;
    (void)text;
    r = mon_command_rename_file(field(f, 0), field(f, 1), &name_refused, why, why_max);
    if (r == 0) return MON_COMMAND_DONE;
    if (r == MON_FILE_DELETE_STOP) return MON_COMMAND_NOT_SUPPORTED;
    if (name_refused) return refuse((uint32_t)r);
    return print_measured(r, seen, "RENAME-FILE", why, why_max);
}

/* SET-FILE-ACCESS <file name>,<public>,<friend>,<own>, as SINTRAN III VSX/500 L did it on lane 2 (nd-lang
 * docs/measurements/set-file-access-2026-12-09.md: LANE2 and SYSTEM at the @ prompt, SFA1 and SFA2, and an ND-100
 * program through 70B, probe MONSF): nothing printed when done; an empty tier left as it was ("SFA1:DATA,R,R" and
 * an empty answer kept the own tier); lower case and "NR" as for 237B; a name with no type is :SYMB ("SFA2
 * R,R,RWACD" set SFA2:SYMB); a fifth parameter is not looked at ("R,R,R,R" set R/R/R; at the @ prompt the
 * parameters of a file system command are read one by one as S3FS CLPAR reads them, as many as it has questions); the owner may set any
 * tier, also after N,N,N; "(LANE2)SFA1:DATA" by LANE2 the same as SFA1:DATA; the own file open for write the
 * same as closed (SFA2). Refusals after an empty line: NO SUCH FILE NAME, ILLEGAL CHARACTER IN PARAMETER (letter
 * X), NOT DIRECTORY ACCESS ((SYSTEM)FMAC-1408D:PROG by LANE2). The work is the routine 237B SetFileAccess uses
 * (mon_file_set_access_letters). */
static int set_file_access(const Fields* f, char* why, size_t why_max) {
    static const int seen[] = {MON_ERR_ILLEGAL_CHARACTER, MON_ERR_NO_SUCH_FILE_NAME, MON_ERR_NOT_DIRECTORY_ACCESS, 0};
    const char* name = field(f, 0);
    const char* const letters[3] = {field(f, 1), field(f, 2), field(f, 3)};
    int r;
    if (name[0] == '\0') return no(why, why_max, "SET-FILE-ACCESS with an empty file name (not measured)");
    if (name[0] == '"') return no(why, why_max, "SET-FILE-ACCESS with a name in quotes (not measured)");
    r = mon_file_set_access_letters(name, letters, MON_SET_ACCESS_COMMAND, why, why_max);
    if (r == 0) return MON_COMMAND_DONE;
    if (r == MON_FILE_DELETE_STOP) return MON_COMMAND_NOT_SUPPORTED;
    /* A file of a user with no pages, from an ND-100 program: CR LF, NO SPACE IN DEFAULT DIRECTORIES, CR LF, P+1 (nd-lang
     * probe SFA317 through 317B, MON lane low's boot 147, 2026-12-25, as SYSTEM: "SET-FIL-ACC (BPUN)BACKUP-E:BPUN
     * RWD,RWD,RWD" after CREATE-USER BPUN, the line INST-BASY-I05 gives). At the @ prompt it was not measured. */
    if (r == MON_ERR_NO_SPACE_DEFAULT_DIR && s_door_now == MON_DOOR_70B_ND100) return refuse((uint32_t)r);
    return print_measured(r, seen, "SET-FILE-ACCESS", why, why_max);
}

static int run_set_file_access(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)text;
    return set_file_access(f, why, why_max);
}

/* Through 70B from an ND-100 program (probe MONSF, lane 2, SYSTEM): the same answers as at the @ prompt, back at P+1
 * with A D T X as loaded (mon_command_line_nd100). The 16 installation programs that reach it pass
 * "SET-FILE-ACCESS (SYSTEM)X-COM-36:MODE RWACD,RWACD,RWACD" on their own MODE file, open for write. A parameter
 * left out asked "OWN ACCESS (R,W,A,C,D IN COMBINATIONS OR N): " at the terminal and took the answer typed there
 * (MONSF 12); asking from a program is not built here, so that form stops by name.
 * From an ND-500 program (probe M70SF, lane 2, LANE2, 2026-12-22; LINKAGE-LOAD-H02's form
 * "SET-FI-ACC,DESCRIPTION-FILE:DESC,R,R,RWACD"): the same answers - set and nothing printed for the short and the
 * full name, CR LF NO SUCH FILE NAME CR LF for a file not there, no error return in any case, and OWN ACCESS asked
 * for a parameter left out. */
static int set_file_access_from_program(const char* params, char* why, size_t why_max) {
    Fields f;
    char caps[FIELD_MAX * 5];
    size_t i = 0;
    memset(&f, 0, sizeof f);
    for (const char* q = params ? params : ""; *q; q++) {
        if (i + 1u >= sizeof caps) return no(why, why_max, "SET-FILE-ACCESS with a parameter text this long");
        caps[i++] = (char)toupper((unsigned char)*q);
    }
    caps[i] = '\0';
    if (cut(caps, &f) != 0) return no(why, why_max, "SET-FILE-ACCESS with parameters that do not fit");
    if (f.n > 1 && f.f[f.n - 1][0] == '\0') f.n--;   /* a comma at the end asks, as at the @ prompt */
    if (f.n < 4)
        return no(why, why_max, "SET-FILE-ACCESS from a program with a parameter left out: SINTRAN asks at "
                                "the terminal (MONSF 12, M70SF d); not built");
    return set_file_access(&f, why, why_max);
}

static int run_list_files(const Fields* f, const char* text, char* why, size_t why_max) {
    char name[FIELD_MAX], params[2 * FIELD_MAX];
    const char* out = field(f, 1);
    (void)text;
    {
        /* The file name is CLPAR's first call with descriptor SS (043474B: 051523B "SS", FILE NAME:) and T = 074B,
         * 60 characters (S3FS 155514B-155521B, LIST-FILES 155476B and FILE-STATISTICS 155500B): longer is TOO
         * LONG PARAMETER (LIST-FILES and 85 A on lane 2, NDInsight S3CP-PARSER/TEST-VECTORS.md V10). */
        S3cpOut o;
        if (s3cp_clpar_string(field(f, 0), 'S', 074u, &o) != S3CP_OK) return refuse(o.err);
    }
    upper(field(f, 0), name, sizeof name);   /* lower case listed as capitals */
    /* An empty file name lists all the user's files, an empty output file is the terminal, on the line or answered
     * (LIST-FILES ,, and LIST-FILES,,,, listed every file of LANE2, LIST-FILES A,, the files that start A; lane 2
     * nd-lang docs/measurements/command-params-lane2-2026-12-09.md). S3FS COLFI (033571B) takes the default file
     * when the name CLPAR gave is empty (033604B-033617B). */
    const bool to_file = out[0] && !output_is_terminal(out);
    MonCommandLines lines = {0};
    int r;
    {
        /* ABC;2 listed nothing, as the pack held no version 2; the host keeps one version */
        char* v = strstr(name, ";2");
        if (v && v[2] == '\0') {
            if (to_file) return no(why, why_max, "LIST-FILES of a version to an output file");
            return MON_COMMAND_DONE;
        }
    }
    snprintf(params, sizeof params, "%s,TERMINAL", name);
    if (!to_file) return mon_command_list_files(params, why, why_max);
    r = mon_command_list_files_to(params, &lines, why, why_max);
    if (r == MON_COMMAND_DONE) {
        /* a refused name came after the file was made: "M1","NQ3:SYMB" left an empty NQ3 */
        const int w = output_write(out, &lines, why, why_max);
        if (w < 0) r = MON_COMMAND_NOT_SUPPORTED;
        else if (w > 0) (void)refuse((uint32_t)w);
        else if (lines.error) (void)refuse(lines.error);
    }
    free(lines.buf);
    return r;
}

/* FILE-STATISTICS <file name>,<output file> (FILST, 006-S3FS 155500B; nd-lang docs/measurements/
 * sintran-commands-2026-12-02.md section 5 and ue-installer-commands-lane2-2026-12-21.md sections 1, 5.12 and
 * 5.14, lane 2). The file name is read as LIST-FILES reads it (CLPAR with descriptor SS, 60 characters), so the
 * files are the ones LIST-FILES selects; each gets its block (mon_file_statistics_block). To a file the same
 * bytes and nothing on the terminal (MUE1 case 11). Not measured, so stopped by name: a version other than ;1, a
 * file on another directory than the main one, and a terminal or peripheral file. */
static int run_file_statistics(const Fields *f, const char *text, char *why, size_t why_max)
{
    char name[FIELD_MAX], params[2 * FIELD_MAX];
    const char *out = field(f, 1);
    (void)text;
    {
        S3cpOut o;
        if (s3cp_clpar_string(field(f, 0), 'S', 074u, &o) != S3CP_OK)
            return refuse(o.err);
    }
    upper(field(f, 0), name, sizeof name);
    const bool to_file = out[0] && !output_is_terminal(out);
    MonCommandLines lines = {0};
    snprintf(params, sizeof params, "%s,TERMINAL", name);
    if (!to_file)
        return mon_command_file_statistics_to(params, NULL, why, why_max);
    int r = mon_command_file_statistics_to(params, &lines, why, why_max);
    if (r == MON_COMMAND_DONE)
    {
        const int w = output_write(out, &lines, why, why_max);
        if (w < 0)
            r = MON_COMMAND_NOT_SUPPORTED;
        else if (w > 0)
            (void)refuse((uint32_t)w);
        else if (lines.error)
            (void)refuse(lines.error);
    }
    free(lines.buf);
    return r;
}

/* FILE-STATISTICS through 70B from an ND-100 program (the UE installer's COPY_NEW_FILE gives FILE-STATISTICS
 * <source>,<file>). nd-lang probe MUE1 cases 10 and 11 on lane 2, SYSTEM: the block on the terminal or the same
 * bytes in the file, back at P+1, as at the @ prompt. Without both parameters SINTRAN asks; not built. */
static int file_statistics_from_program(const char *params, char *why, size_t why_max)
{
    Fields f;
    memset(&f, 0, sizeof f);
    if (cut(params ? params : "", &f) != 0 || f.n != 2 || field(&f, 1)[0] == '\0')
        return no(why, why_max,
                  "FILE-STATISTICS through 70B with other than a file name and an output file: not "
                  "measured");
    return run_file_statistics(&f, NULL, why, why_max);
}

/* Through 70B from an ND-100 program (nd-lang probe MOYP, lane 2, SYSTEM, docs/measurements/
 * set-temporary-file-lane2-2026-12-13.md section 5): LIST-FILES MOY,TERMINAL listed the files that start MOY, one
 * line each ending CR LF and nothing before the first, and came back at P+1 with A D T X as loaded
 * (mon_command_line_nd100). The same routine as at the @ prompt. Without an output file, "LIST-FILES MOY" and
 * "LIST-FILES MOY," (probes MOYL, MOYN), SINTRAN III did not come back until a key was typed and the program's
 * output before it did not show; what it asks there was not seen, so that stops by name. An output file other
 * than the terminal is written as at the @ prompt (probes M70L and M70LG, below). */
static int list_files_from_program(const char* params, char* why, size_t why_max) {
    Fields f;
    char caps[FIELD_MAX * 3];
    size_t i = 0;
    memset(&f, 0, sizeof f);
    /* in capitals, as SET-FILE-ACCESS takes them from a program */
    for (const char* q = params ? params : ""; *q; q++) {
        if (i + 1u >= sizeof caps) return no(why, why_max, "LIST-FILES with a parameter text this long");
        caps[i++] = (char)toupper((unsigned char)*q);
    }
    caps[i] = 0;
    if (cut(caps, &f) != 0) return no(why, why_max, "LIST-FILES with parameters that do not fit");
    /* Three fields with the second and third empty, FIND-FILE's "LIST-FILE ()GREP,," (nd-lang probe M70LF, lane 2,
     * SYSTEM, docs/measurements/moncall-70b-list-files-find-file-lane2-2026-12-22.md): listed to the terminal at
     * once, the same lines as MOYP, and back at P+1; a name no file fits printed nothing. Two fields with the
     * second empty (MOYN) waited for a key: that one still stops below. Why the two differ was not followed. */
    /* Three fields or more, all after the first empty: the L07 carve's parameter reader CLPAR asks only for a
     * parameter missing at the CR; one that starts at a comma is empty and is not asked (NDInsight
     * re/command-processor LIFIL page, 2026-12-25), so "LIST-FILES,,,," lists as ",," does. */
    bool rest_empty = f.n >= 3;
    for (int k = 1; rest_empty && k < f.n; k++) rest_empty = f.f[k][0] == '\0';
    if (rest_empty) {
        /* "()NAME": the empty user part listed the logged-in user's own files there (M70LF case 04, SYSTEM's
         * M70LF:MAC and :BRF). It is taken off only in this form; "()" at the @ prompt was not measured. */
        if (f.f[0][0] == '(' && f.f[0][1] == ')') memmove(f.f[0], f.f[0] + 2, strlen(f.f[0] + 2) + 1u);
        f.n = 2;
        snprintf(f.f[1], sizeof f.f[1], "%s", "TERMINAL");
        return run_list_files(&f, NULL, why, why_max);
    }
    /* Through 317B from an ND-500 program only "NAME,," was measured (nd-lang probe M317L, lane 2 boot 143: the FILE
     * lines, or nothing when no file fits, and the normal return, ERRCODE 0), above. */
    if (s_door_now == MON_DOOR_317B)
        return no(why, why_max, "LIST-FILES through 317B with other than a name and two empty fields: not measured");
    if (f.n != 2 || f.f[1][0] == '\0')
        return no(why, why_max, "LIST-FILES from an ND-100 program without an output file (SINTRAN III waits for the "
                                "terminal): not measured");
    /* To an output file: as at the @ prompt (run_list_files, output_write). Measured from an ND-100 program to an
     * existing file (nd-lang probe M70L, lane 2, SYSTEM, 2026-12-24: the file held the listing line only, with even
     * parity) and from an ND-500 program (nd-lang probe nd500-probes/M70LG.PLNC, user LANE2: to the user's file the
     * same; to (SYSTEM)DESCRIPTION-FILE:DESC the user had none of, NOT WRITE ACCESS and no error return), the line
     * LINKAGE-LOAD-H02 gives at SET-DOMAIN. This routine is both programs' door (PROGRAMS in the list). */
    return run_list_files(&f, NULL, why, why_max);
}

/* Through 70B from an ND-100 program (nd-lang probes MOYA cases 05 and 06 and MOYJ, lane 2, SYSTEM,
 * docs/measurements/s85-command-lines-70b-lane2-2026-12-13.md): COPY-FILE "MOYB:SYMB" MOYA:MAC copied MOYA:MAC
 * to a new MOYB:SYMB and printed nothing, COPY-FILE MOYB:SYMB MOYA:MAC onto the file then there the same, and a
 * source not there printed CR LF, "MOYA:MAC", CR LF, NO SUCH FILE NAME, CR LF; each back at P+1 with A D T X as
 * loaded (mon_command_line_nd100). The same routine as at the @ prompt. A parameter left out (SINTRAN would ask at
 * the terminal) was not measured from a program and stops by name. */
static int copy_file_from_program(const char* params, char* why, size_t why_max) {
    Fields f;
    memset(&f, 0, sizeof f);
    if (cut(params ? params : "", &f) != 0) return no(why, why_max, "COPY-FILE with parameters that do not fit");
    if (f.n != 2 || f.f[0][0] == '\0' || f.f[1][0] == '\0')
        return no(why, why_max, "COPY-FILE from an ND-100 program with other than two names (SINTRAN asks at the "
                                "terminal for one left out): not measured");
    return mon_command_copy_file_given(f.f[0], f.f[1], why, why_max);
}

static int run_copy_file(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)text;
    if (f->n != 2) return no(why, why_max, "COPY-FILE with other than two parameters");
    /* both read by CLPAR; an empty one is a name every file fits (lane 2: C6 ,A printed "" and AMBIGUOUS FILE NAME) */
    return mon_command_copy_file_given(f->f[0], f->f[1], why, why_max);
}

static int run_terminal_mode(const Fields* f, const char* text, char* why, size_t why_max) {
    char params[3 * FIELD_MAX + 1]; /* three commas and three fields of at most FIELD_MAX - 1 */
    int r;
    (void)text;
    snprintf(params, sizeof params, ",%s,%s,%s", field(f, 0), field(f, 1), field(f, 2));
    r = mon_command_terminal_mode(params, why, why_max);
    if (r == MON_COMMAND_DONE) mon_command_put_text("\r\n"); /* N,N,N and the answered questions */
    return r;
}

static int run_who_is_on(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)f; (void)text;  /* WHO-IS-ON X, WHO-IS-ON , : passed over */
    return mon_command_who_is_on("", why, why_max);
}

static int run_time_used(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)f; (void)text;  /* a parameter is passed over (section 4) */
    return mon_command_time_used("", why, why_max);
}

static int run_logout(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)f;
    /* In a batch job LOGOUT is ILLEGAL COMMAND and the job is aborted (lane 2, BJ5: "@LOGOUT\r\r\n\r\nILLEGAL
     * COMMAND\r\n *** BATCH JOB ABORTED ***"; nd-lang docs/measurements/batch-jobs-2026-12-09.md). */
    if (mon_mode_in_batch()) {
        mon_mode_illegal_command();
        return MON_COMMAND_DONE;
    }
    return mon_command_logout(text, why, why_max);
}

/* LOGOUT through 70B from an ND-100 program (UE-LOGIN-C03; nd-lang probe MPBS, lane 2, SYSTEM, the first program
 * of the log-in, docs/measurements/lane-b-round7-2026-12-14.md section 5): the time line and --EXIT-- as LOGOUT at
 * the prompt prints them, the call did not come back, and the terminal was logged out (ESCAPE then gave the header
 * and ENTER). The same log-out as at the prompt (mon_command_logout): that terminal only. LOGOUT with a parameter
 * from a program was not measured and stops by name. */
static int logout_from_program(const char* params, char* why, size_t why_max) {
    const char* p = params ? params : "";
    while (*p == ' ') p++;
    if (*p != '\0') return no(why, why_max, "LOGOUT from an ND-100 program with a parameter: not measured");
    const int r = mon_command_logout(params, why, why_max);
    return (r == MON_COMMAND_DONE) ? MON_COMMAND_END_PROGRAM : r;
}

/* APPEND-SPOOLING-FILE through 70B from an ND-100 program (FONTLOAD). Its body is APPES, S3FS 163235B
 * (NDInsight versions/L-VSX-500/re/006-S3FS.dis; nd-lang docs/measurements/lane-b-round8-2026-12-14.md
 * section 1). The first parameter is read with descriptor DPFNA 044105B ("SF", PERIPHERAL FILE NAME: ) by
 * CLPAR/DLPAR, then looked up by 165161B: GFILI 057173B with T = -1 (the own directory, then SYSTEM's when no
 * user is named), GDIRT, ROBJE, and a test of the object's type bits; a file that is no peripheral gives
 * error 206B NOT PERIPHERAL FILE, a GFILI failure its own error. Only then come the file to print and the
 * copies. Measured on lane 2 as SYSTEM (nd-lang probes MPBL, MPBT): no type given and only NAME:SYMB there:
 * NOT PERIPHERAL FILE, so :SYMB is the type when none is given; only NAME:DATA there, no file of the name,
 * or a typed name not there (HELP, HELP:PROG; the pack has no (SYSTEM)HELP:PROG, ndtool -t): NO SUCH FILE
 * NAME; each between CR LF and CR LF, back at P+1 with A D T X as loaded, also when the file to print is
 * there. Not built, each stops by name: a real peripheral or spooling file (LINE-PRINTER asks for a text,
 * MPBL 06; the queue entry is not carved), a name of another user, a file found only under SYSTEM for
 * another user (not measured), and no parameter (it would ask). */
static int append_spooling_from_program(const char* params, char* why, size_t why_max) {
    char name[FIELD_MAX];
    char path[1024];
    char text[200];
    const char* p = params ? params : "";
    size_t n = 0;
    while (*p == ' ') p++;
    while (*p && *p != ' ' && *p != ',') {
        if (n + 1u >= sizeof name) return no(why, why_max, "APPEND-SPOOLING-FILE through 70B: a name this long");
        name[n++] = (char)toupper((unsigned char)*p++);
    }
    name[n] = '\0';
    if (n == 0) return no(why, why_max, "APPEND-SPOOLING-FILE through 70B with no peripheral file name (it asks)");
    if (name[0] == '(' || name[0] == '"')
        return no(why, why_max, "APPEND-SPOOLING-FILE through 70B with a user or quotes in the name: not measured");
    if (strcmp(name, "LINE-PRINTER") == 0 || mon_name_is_terminal(name))
        return no(why, why_max, "APPEND-SPOOLING-FILE through 70B to a real peripheral file: the spooling queue "
                                "is not built");
    int r = mon_file_host_path(name, "SYMB", path, sizeof path, text, sizeof text);
    if (r == MON_ERR_NO_SUCH_FILE_NAME && strcasecmp(mon_config_get_current_user(), "SYSTEM") != 0) {
        char sys[FIELD_MAX + 10];
        (void)snprintf(sys, sizeof sys, "(SYSTEM)%s", name);
        const int rs = mon_file_host_path_read(sys, "SYMB", path, sizeof path, text, sizeof text);
        if (rs == 0 || rs == MON_ERR_NOT_DIRECTORY_ACCESS)
            return no(why, why_max, "APPEND-SPOOLING-FILE through 70B of a file found under SYSTEM for another "
                                    "user: not measured");
    }
    if (r == MON_ERR_NO_SUCH_FILE_NAME) return refuse(MON_ERR_NO_SUCH_FILE_NAME);
    if (r != 0) return no(why, why_max, "APPEND-SPOOLING-FILE through 70B: a look-up answer not measured");
    uint32_t flags = 0;
    const int x = mon_xat_get_u32(path, MON_XAT_FILE_TYPE_FLAGS_KEY, &flags, text, sizeof text);
    if (x < 0) return no(why, why_max, "APPEND-SPOOLING-FILE through 70B: the file's type bits not read");
    if (x > 0 && (flags & (FILETYPE_TERMINAL | FILETYPE_PERIPHERAL | FILETYPE_SPOOLING | FILETYPE_MAGTAPE)))
        return no(why, why_max, "APPEND-SPOOLING-FILE through 70B to a peripheral file: the spooling queue is "
                                "not built");
    return refuse(0206); /* NOT PERIPHERAL FILE */
}

/* LIST-DIRECTORIES-ENTERED <directory name>,<output file> through 70B from an ND-100 program (INST-BASY-I05 gives
 * "LIST-DIRECTORIES-ENTERED 210337,(SYSTEM)TEMP-FILE-37D:TEMP"). Lane 2, SYSTEM: with no directory of that name
 * entered and the output file not there, CR LF, NO SUCH FILE NAME, CR LF (nd-lang probe MPBR case 02,
 * docs/measurements/lane-b-round7-2026-12-14.md section 4); with the file there nothing printed, and the file then
 * held CR LF CR LF with even parity, 4 bytes (probe MPBT case 09, ndtool -x of the pack; docs/measurements/
 * lane-b-round8-2026-12-14.md section 2); each back at P+1 with A D T X as loaded.
 * UE-INST-C07's form "LIST-DIRECTORIES-ENTERED,,UE-INST-ERMSG-C:TEMP" - the first comma ends the command word, the
 * directory name is empty (probe MPBU, the same section 2): the file not there NO SUCH FILE NAME; there nothing
 * printed, and the file held CR LF CR LF, "DIR INDEX 0 : DISC-75MB-1 UNIT 0 : PACK-ONE", CR LF, even parity, 49
 * bytes - every entered directory (lane 2 had one). The device name and unit come from the host's directory list
 * (MonDirectoryInfo.device); a host that gives none stops by name (what sintranx's pack is called is the owner's
 * decision, BUGS M153). The UE installer's FIND_DIR gives LIST-DIRECTORIES <directory start>,<file>, the short
 * form (no other command starts so). Lane 2, SYSTEM, the UE floppy entered at index 40 (nd-lang probe MUE1, docs/
 * measurements/ue-installer-commands-lane2-2026-12-21.md section 1 cases 04 06 07, section 2 for ,,TERMINAL): the
 * start of an entered directory's name gives its line with the full name; a name no entered directory starts with
 * gives CR LF CR LF only, no error; an empty name lists every entered directory; TERMINAL or a file alike. DIRST
 * (006-S3FS 141531B, 142073B and 142114B) prints the index and the unit with DECIM, so both are decimal. Not
 * measured, each stops by name: a start that more than one entered directory has, another name for the terminal,
 * and other than two parameters. */
/* CLEAR-DEFAULT-DIRECTORY <directory name> (L07 006-S3FS CDDIR 141403B; SET-DEFAULT-DIRECTORY CMDIR 141401B runs the
 * same body with one flag set): CLPAR reads the name, GDIRI looks the directory up (not entered: the error back), for
 * clear a word 25 of the entry that is not 0 gives 053B USER IS ENTERED, else bit 14 of word 0 is cleared, nothing
 * printed. Lane 2 (run nfr1, the NOTIS lane, typed at @ as SYSTEM): the entered floppy 210691C02-EN-01D gave nothing,
 * twice; ZZNOSUCHDIR and the floppy after RELEASE-DIRECTORY gave DIRECTORY NOT ENTERED. Here the default mark is the
 * host's (MonDirectoryInfo.is_default) and ndmonlib cannot change it, so a directory that is a default one stops by
 * name; one that is not has nothing to clear. The main directory and what word 25 counts were not measured or read
 * (the floppy's was 0 on lane 2). */
static int clear_default_directory(const char* name, char* why, size_t why_max) {
    MonDirectoryInfo d;
    char dir[FIELD_MAX];
    upper(name, dir, sizeof dir);
    if (dir[0] == '\0') return no(why, why_max, "CLEAR-DEFAULT-DIRECTORY with no name (SINTRAN asks): not measured");
    const int fr = mon_directory_find(dir, &d);
    if (fr == 026) return refuse(026);   /* DIRECTORY NOT ENTERED */
    if (fr != 0) return no(why, why_max, "CLEAR-DEFAULT-DIRECTORY with an ambiguous name, or the list not read: not measured");
    if (d.is_main) return no(why, why_max, "CLEAR-DEFAULT-DIRECTORY of the main directory: not measured");
    if (d.is_default)
        return no(why, why_max, "CLEAR-DEFAULT-DIRECTORY of a default directory other than the main one: not built");
    return MON_COMMAND_DONE;   /* not a default one: nothing to clear, nothing printed */
}

static int clear_default_directory_from_program(const char* params, char* why, size_t why_max) {
    Fields f;
    memset(&f, 0, sizeof f);
    if (cut(params ? params : "", &f) != 0 || f.n != 1)
        return no(why, why_max, "CLEAR-DEFAULT-DIRECTORY through 70B with other than one name: not measured");
    return clear_default_directory(field(&f, 0), why, why_max);
}

/* SET-PERMANENT-OPEN <file number> through 70B from an ND-500 program (the PLANC linker's SET-DOMAIN: "SET-PERMANENT-OPEN
 * 101B" on its open file; the application lane, lane 2, WSL ~/app-keep/spo2: nothing printed, the linker went on).
 * The worker (006-S3FS 124542B) reads one number and calls SETPO, MON 236B's routine (mon_file_table_set_permanent,
 * BUGS M215). Only an octal number ending in B is taken (the linker's form); a number that is not open, any other
 * form and a number left out were not measured through 70B and stop by name. */
/* From an ND-100 program (70B or 317B, one body): NOTIS-ID's "SET-PERMANENT-OPE 102," (MON lane low's boot 2, probe
 * NIDPO, as SYSTEM): on the open 102 nothing printed and the file marked; with 102 not open CR LF, NO FILE OPEN WITH
 * THIS NUMBER, CR LF; both back at P+1 with A D T X as loaded. Only that form is taken: a plain octal number (no B),
 * then the empty field of the comma at the end. Any other form from an ND-100 program stops by name. */
static int set_permanent_open_from_nd100(const Fields* f, char* why, size_t why_max) {
    const char* t = field(f, 0);
    const size_t len = strlen(t);
    unsigned n = 0;
    if (f->n != 2 || field(f, 1)[0] != '\0' || len < 1u || len > 6u)
        return no(why, why_max, "SET-PERMANENT-OPEN through 70B from an ND-100 program in a form other than "
                  "\"n,\" (not measured)");
    for (size_t i = 0; i < len; i++) {
        if (t[i] < '0' || t[i] > '7')
            return no(why, why_max, "SET-PERMANENT-OPEN through 70B from an ND-100 program with a number not "
                      "written as plain octal (not measured)");
        n = n * 8u + (unsigned)(t[i] - '0');
    }
    if (n < 0100u || n > 0177u)
        return no(why, why_max, "SET-PERMANENT-OPEN through 70B from an ND-100 program of a number outside "
                  "100B-177B (not measured)");
    if (mon_file_table_set_permanent((int)n) != 0) return refuse(0132);   /* NO FILE OPEN WITH THIS NUMBER */
    return MON_COMMAND_DONE;   /* nothing printed (NIDPO 01) */
}

static int set_permanent_open_from_program(const char* params, char* why, size_t why_max) {
    Fields f;
    memset(&f, 0, sizeof f);
    if (s_door_now == MON_DOOR_70B_ND100) {
        if (cut(params ? params : "", &f) != 0)
            return no(why, why_max, "SET-PERMANENT-OPEN through 70B from an ND-100 program: the text not cut");
        return set_permanent_open_from_nd100(&f, why, why_max);
    }
    if (cut(params ? params : "", &f) != 0 || f.n != 1 || field(&f, 0)[0] == '\0')
        return no(why, why_max, "SET-PERMANENT-OPEN through 70B with other than one file number: not measured");
    const char* t = field(&f, 0);
    const size_t len = strlen(t);
    unsigned n = 0;
    if (len < 2u || len > 7u || (t[len - 1] != 'B' && t[len - 1] != 'b'))
        return no(why, why_max, "SET-PERMANENT-OPEN through 70B with a number not written as octal with B: not measured");
    for (size_t i = 0; i + 1u < len; i++) {
        if (t[i] < '0' || t[i] > '7')
            return no(why, why_max, "SET-PERMANENT-OPEN through 70B with a number not written as octal with B: not measured");
        n = n * 8u + (unsigned)(t[i] - '0');
    }
    if (mon_file_table_set_permanent((int)n) != 0)
        return no(why, why_max, "SET-PERMANENT-OPEN through 70B of a number no file is open under: not measured");
    return MON_COMMAND_DONE;   /* nothing printed (spo2) */
}

/* CLOSE-FILE n from an ND-100 program (70B or 317B): NOTIS-ID's "CLOSE-FILE 102" (MON lane low's boot 2, probe
 * NIDPO, as SYSTEM): 102 open and marked by SET-PERMANENT-OPE closed, nothing printed; 102 not open, nothing printed
 * (also in boot 1); both back at P+1 with A D T X as loaded. Only a plain octal number 100B-177B is taken; -1, -2,
 * a number with B or D, and other forms stop by name. */
static int close_file_from_program(const char* params, char* why, size_t why_max) {
    Fields f;
    memset(&f, 0, sizeof f);
    if (cut(params ? params : "", &f) != 0 || f.n != 1)
        return no(why, why_max, "CLOSE-FILE through 70B from an ND-100 program with other than one number (not "
                  "measured)");
    const char* t = field(&f, 0);
    const size_t len = strlen(t);
    unsigned n = 0;
    if (len < 1u || len > 6u)
        return no(why, why_max, "CLOSE-FILE through 70B from an ND-100 program with an empty or long number (not "
                  "measured)");
    for (size_t i = 0; i < len; i++) {
        if (t[i] < '0' || t[i] > '7')
            return no(why, why_max, "CLOSE-FILE through 70B from an ND-100 program with a number not written as "
                      "plain octal (not measured)");
        n = n * 8u + (unsigned)(t[i] - '0');
    }
    if (n < 0100u || n > 0177u)
        return no(why, why_max, "CLOSE-FILE through 70B from an ND-100 program of a number outside 100B-177B (not "
                  "measured)");
    if (mon_session()->open_files[n - FILE_NUMBER_MIN].in_use && mon_file_close((int)n) != 0)
        return no(why, why_max, "CLOSE-FILE through 70B from an ND-100 program: the close failed");
    return MON_COMMAND_DONE;   /* nothing printed, open or not (NIDPO 02 and 04) */
}

static int list_dirs_from_program(const char* params, char* why, size_t why_max) {
    Fields f;
    char dir[FIELD_MAX], out[FIELD_MAX], line[160];
    MonDirectoryInfo d;
    const char* p = params ? params : "";
    const char* const start = p;
    while (*p == ' ') p++;
    /* The comma that ends the command word (MPBU: LIST-DIRECTORIES-ENTERED,,<file>). After a space the command word
     * has already ended, and the comma separates the fields: LIST-DIRECTORIES ,<file> is an empty directory name and
     * the file (the NOTIS lane's run l2/nfr1 on lane 2, at @: "LIST-DIRECTORIES ,(SYSTEM)NOTIS-LD2:TEMP" wrote the
     * list of every entered directory, as ",TERMINAL" printed it; new-planc docs/measurements/notis-lane-2026-12-23.md). */
    if (*p == ',' && p == start) p++;
    memset(&f, 0, sizeof f);
    /* INSTALL-UNIQ's line LIST-DIRECTORIES-ENTERED,,,, (four empty fields after the command word's comma) and
     * LIST-DIRECTORIES-ENTERED,,TERMINAL: the list on the terminal (nd-lang probe MPEJ cases 01 and 03, lane 2,
     * SYSTEM, docs/measurements/317b-lane2-2026-12-17.md): CR LF CR LF, a line per entered directory, P+1.
     * LIST-DIRECTORIES-ENTERED,, asked OUTPUT FILE: (case 02); not built. */
    bool to_terminal = false;
    const int cr = cut(p, &f);
    if (cr == 0 && f.n == 4 && !f.f[0][0] && !f.f[1][0] && !f.f[2][0] && !f.f[3][0]) {
        to_terminal = true;
        f.n = 2;
    } else if (cr != 0 || f.n != 2 || f.f[1][0] == '\0') {
        return no(why, why_max, "LIST-DIRECTORIES-ENTERED through 70B with other than a directory name and an output "
                                "file: not measured");
    }
    upper(field(&f, 0), dir, sizeof dir);
    upper(field(&f, 1), out, sizeof out);
    if (!to_terminal && output_is_terminal(out)) {
        if (strcmp(out, "TERMINAL") != 0)
            return no(why, why_max,
                      "LIST-DIRECTORIES-ENTERED through 70B to another name for the terminal: not "
                      "measured");
        to_terminal = true;
    }
    const int n = mon_hf_dir_count();
    if (n < 0) return no(why, why_max, "LIST-DIRECTORIES-ENTERED: the host cannot list the directories");
    static char text[sizeof line + 8];
    size_t len = 4u;
    memcpy(text, "\r\n\r\n", 4u);
    const char* stop = NULL;
    int found = 0;
    for (int i = 0; i < n && stop == NULL; i++) {
        if (mon_hf_dir_entry(i, &d) != 0) return no(why, why_max, "LIST-DIRECTORIES-ENTERED: a directory entry not read");
        /* the name as COMPS takes it: a start, a '-' skipping to the stored name's next '-' (MON lane low boot 5,
         * lane 2: 211093A--01D listed 211093A00-EN-01D; boot 4: P--ONE did not list PACK-ONE) */
        if (dir[0] != '\0' && mon_sintran_comps(dir, d.name) == 0) continue;
        if (dir[0] != '\0' && ++found > 1)
        {
            stop = "LIST-DIRECTORIES-ENTERED through 70B of a start more than one entered "
                   "directory has: not measured";
        }
        else if (d.device[0] == '\0')
        {
            stop = "LIST-DIRECTORIES-ENTERED through 70B: no device name is known for the directory";
        }
        else if (d.index < 0 || d.unit < 0)
        {
            stop = "LIST-DIRECTORIES-ENTERED through 70B: the host gave a negative directory index "
                   "or unit";
        }
        else
        {
            const int w = snprintf(line, sizeof line, "DIR INDEX %d : %s UNIT %d : %s\r\n", d.index, d.device, d.unit,
                                   d.name);
            if (w < 0 || (size_t)w >= sizeof line || len + (size_t)w > sizeof text)
                return no(why, why_max, "LIST-DIRECTORIES-ENTERED through 70B: a directory line this long");
            memcpy(text + len, line, (size_t)w);
            len += (size_t)w;
        }
    }
    if (stop != NULL && to_terminal) return no(why, why_max, stop);
    if (to_terminal) {
        text[len] = '\0';
        mon_command_put_text(text);
        return MON_COMMAND_DONE;
    }
    if (stop != NULL) {
        /* The output file not there is NO SUCH FILE NAME whatever is listed (MPBR 02, MPBU); only then the stop. The
         * name is looked up, never opened (an open would make a quoted name's file or cut an old one). */
        char path[512], ftext[200];
        if (out[0] != '"' && strcasecmp(out, "LINE-PRINTER") != 0 &&
            mon_file_host_path(out, "SYMB", path, sizeof path, ftext, sizeof ftext) == MON_ERR_NO_SUCH_FILE_NAME &&
            !mon_name_is_terminal(out))
            return refuse(MON_ERR_NO_SUCH_FILE_NAME);
        return no(why, why_max, stop);
    }
    MonCommandLines lines;
    memset(&lines, 0, sizeof lines);
    lines.buf = text; /* output_write adds the parity bit in place */
    lines.n = len;
    lines.cap = sizeof text;
    const int r = output_write(out, &lines, why, why_max);
    if (r == 0) return MON_COMMAND_DONE;
    if (r > 0) return refuse((uint32_t)r);
    return MON_COMMAND_NOT_SUPPORTED;
}

/* LIST-MASS-STORAGE-UNITS <output file> through 70B from an ND-100 program (COS-BAS-IN-E04 gives
 * "LIST-MASS-STORAGE-UNITS (SYSTEM)TEMP-FILE-1D:TEMP" through 317B). The L07 carve (006-S3FS 142614B-143032B, the
 * command record 245): it walks the directory table's 24-word entries, an index counted from 0, an entry with word 1
 * 0 printing nothing, and prints for each "DIR INDEX <n> : <device> UNIT <u>", then " FIXED CARTRIDGE" or
 * " REMOVABLE CARTRIDGE" and " SUBUNIT <s>" by bits of word 2, and CR LF; no directory name. Lane 2 (MON lane low
 * boot 71, SYSTEM, only the main pack entered): nothing on the terminal, the file holds CR LF CR LF,
 * "DIR INDEX 0 : DISC-75MB-1 UNIT 0", CR LF, even parity, 38 bytes, and a second run writes the same 38 bytes again.
 * Not measured, each stops by name: more than one entered directory (the cartridge and subunit parts, and whether a
 * unit with no directory entered is listed), no parameter (OUTPUT FILE: asked), the terminal as the output. */
static int list_mass_from_program(const char* params, char* why, size_t why_max) {
    Fields f;
    char out[FIELD_MAX];
    MonDirectoryInfo d;
    const char* p = params ? params : "";
    while (*p == ' ') p++;
    if (*p == ',') p++; /* the comma that ends the command word, as LIST-DIRECTORIES-ENTERED takes it */
    memset(&f, 0, sizeof f);
    if (cut(p, &f) != 0 || f.n != 1 || f.f[0][0] == '\0')
        return no(why, why_max, "LIST-MASS-STORAGE-UNITS through 70B with other than an output file: not measured");
    upper(field(&f, 0), out, sizeof out);
    if (output_is_terminal(out))
        return no(why, why_max, "LIST-MASS-STORAGE-UNITS through 70B to the terminal: not measured");
    const int n = mon_hf_dir_count();
    if (n < 0) return no(why, why_max, "LIST-MASS-STORAGE-UNITS: the host cannot list the directories");
    if (n != 1)
        return no(why, why_max, "LIST-MASS-STORAGE-UNITS with more than the main pack entered: not measured");
    if (mon_hf_dir_entry(0, &d) != 0) return no(why, why_max, "LIST-MASS-STORAGE-UNITS: a directory entry not read");
    if (d.device[0] == '\0')
        return no(why, why_max, "LIST-MASS-STORAGE-UNITS: no device name is known for the main pack");
    if (d.index < 0 || d.unit < 0)
        return no(why, why_max, "LIST-MASS-STORAGE-UNITS: the host gave a negative directory index or unit");
    static char text[128];
    const int w = snprintf(text, sizeof text, "\r\n\r\nDIR INDEX %d : %s UNIT %d\r\n", d.index, d.device, d.unit);
    if (w < 0 || (size_t)w >= sizeof text) return no(why, why_max, "LIST-MASS-STORAGE-UNITS: a line this long");
    MonCommandLines lines;
    memset(&lines, 0, sizeof lines);
    lines.buf = text; /* output_write adds the parity bit in place */
    lines.n = (size_t)w;
    lines.cap = sizeof text;
    const int r = output_write(out, &lines, why, why_max);
    if (r == 0) return MON_COMMAND_DONE;
    if (r > 0) return refuse((uint32_t)r);
    return MON_COMMAND_NOT_SUPPORTED;
}

/* The pages a directory takes for itself, by the L07 carve (NDInsight file-system-s3fs routines/141531-DIRST/
 * README.md): CREATE-DIRECTORY page 0 and the bit file (3 pages for lane 2's 36945), WUSER the user file's index and
 * data page, WOBJE the object file's index page. Taken off both counts below; the owner's decision 2026-12-21. */
#define DIRSTAT_OWN_PAGES 7

/* The worked-out counts of a directory of size pages (BUGS M174, the owner's decision 2026-12-21): UNRESERVED the size
 * less every user's reserved pages less DIRSTAT_OWN_PAGES, UNUSED the size less every user's used pages less
 * DIRSTAT_OWN_PAGES, both kept to 0 at the least. The one routine for DIRECTORY-STATISTICS and GIVE-USER-SPACE.
 * 0, or -1 with why when a user's counts are not known (no number is made up). */
static int dir_counts(int64_t size, int64_t* unreserved, int64_t* unused, char* why, size_t why_max) {
    char user[FIELD_MAX];
    int64_t reserved = 0;
    int64_t used = 0;
    for (size_t i = 0; mon_config_get_user_at(i, user, sizeof user) == 1; i++) {
        int64_t r = 0;
        int64_t u = 0;
        if (mon_config_get_user_pages(user, &r, &u) != MON_USER_PAGES_KNOWN) {
            snprintf(why, why_max, "the page counts of user %s are not known", user);
            return -1;
        }
        reserved += r;
        used += u;
    }
    *unreserved = size - reserved - DIRSTAT_OWN_PAGES;
    *unused = size - used - DIRSTAT_OWN_PAGES;
    if (*unreserved < 0) *unreserved = 0;
    if (*unused < 0) *unused = 0;
    return 0;
}

/* The marker command_ask's parameters start with once DIRECTORY-STATISTICS has asked (mon_command_ask_params_nd100):
 * the answers come after it, an empty answer kept as an empty field. A program's own line cannot hold it. */
#define DIRSTAT_ASKED '\001'

/* DIRECTORY-STATISTICS <directory name>,<output file> through 70B from an ND-100 program (INST-BASY-I05 gives
 * ",(SYSTEM)TEMP-FILE-37D:TEMP" through 317B). Lane 2, SYSTEM (nd-lang docs/measurements/test-system-layout-
 * 2026-12-13.md rounds 29 to 31; probe DSTA, command files DST2, DST3), A D T X as loaded and P+1 after each:
 * - the output file not there: CR LF, NO SUCH FILE NAME, CR LF;
 * - no parameters: DIRECTORY NAME: and OUTPUT FILE: asked; both answered with RETURN: the text on the terminal;
 * - an existing output file, with an empty name or PACK-ONE: nothing printed, the file holds the text, even parity:
 *   CR LF CR LF, "DIR INDEX 0 : DISC-75MB-1 UNIT 0 : PACK-ONE", CR LF, six blanks, "(MAIN AND DEFAULT DIRECTORY)",
 *   CR LF, six blanks, "n PAGES UNRESERVED AND n PAGES UNUSED OUT OF n PAGES", CR LF, six blanks, "MAXIMUM UNUSED
 *   CONTIGUOUS AREA ON DIRECTORY n PAGES", CR LF. The numbers without padding (19381 between single blanks).
 * The four numbers. SINTRAN (DIRST 141531B, L07 S3FS): UNRESERVED the count kept in the directory (field 23B),
 * UNUSED the 0 bits of the bit file, OUT OF the directory's size, the largest area the longest run of 0 bits.
 * A folder root has no bit file and no such count, so these are sintranx's own emulated counts for a folder root,
 * the owner's decision 2026-12-21 (BUGS M174): OUT OF the size the host gives; UNRESERVED the size less every
 * user's reserved pages less DIRSTAT_OWN_PAGES; UNUSED the size less every user's used pages less
 * DIRSTAT_OWN_PAGES; the largest area = UNUSED (a folder has no gaps). They are not SINTRAN's bit-file counts: on
 * the lane-2 pack UNUSED was 19381 (DST2) and 19371 (DSTA), these give 19432 with its users' counts.
 * Each count is kept to 0 .. the size; the size is at most MON_DIRECTORY_MAX_PAGES (mon_host_files.h).
 * Stops by name: no size from the host, a size above that, a user whose counts are not known, more than one
 * directory, a directory that is not both main and default, an index or unit above 7, no directory fitting the name
 * with an output file, other than two parameters, and an answer given to only one question. */
/* One directory's block of DIRECTORY-STATISTICS into buf: its length, or -1 with why (a stop by name). A directory on
 * a disc image takes the counts the host read from the image (MonDirectoryInfo.has_disc_counts, the owner's decision
 * 2026-12-26); the main and default directory with none is the folder root, with sintranx's own counts (BUGS M174);
 * any other stops by name. The "(MAIN AND DEFAULT DIRECTORY)" line: printed for PACK-ONE, main and default, and not
 * for a floppy that was neither (boot 129); a directory that is one and not the other was not measured. */
static int dirstat_block(const MonDirectoryInfo *d, char *buf, size_t max, char *why, size_t why_max)
{
    if (d->device[0] == '\0')
        return no(why, why_max, "DIRECTORY-STATISTICS: no device name is known for the directory");
    if (d->unit < 0 || d->unit > 7)
        return no(why, why_max, "DIRECTORY-STATISTICS: a unit above 7: not measured");
    if (d->is_main != d->is_default)
        return no(why, why_max,
                  "DIRECTORY-STATISTICS of a directory that is main and not default, or default and not main: "
                  "its heading line not measured");
    if (d->size_pages == 0u)
        return no(why, why_max, "DIRECTORY-STATISTICS: no size is set for the directory"); /* BUGS M174 */
    if (d->size_pages > MON_DIRECTORY_MAX_PAGES)
        return no(why, why_max, "DIRECTORY-STATISTICS: the size set for the directory is larger than SINTRAN can hold");
    const int64_t size = (int64_t)d->size_pages;
    int64_t unreserved = 0, unused = 0, largest = 0;
    if (d->has_disc_counts)
    {
        unreserved = (int64_t)d->pages_unreserved;
        unused = (int64_t)d->pages_unused;
        largest = (int64_t)d->largest_free_area;
        if (unreserved > size || unused > size || largest > unused)
            return no(why, why_max, "DIRECTORY-STATISTICS: the host's counts for the disc do not fit its size");
    }
    else
    {
        if (!d->is_main)
            return no(why, why_max,
                      "DIRECTORY-STATISTICS of a directory on a disc whose counts the host does not give");
        if (d->index < 0 || d->index > 7)
            return no(why, why_max, "DIRECTORY-STATISTICS: a directory index above 7: not measured");
        /* every user's counts (dir_counts); one not known stops by name, no number is made up. Kept to 0 .. the size
         * (the owner's decision 2026-12-21); the size is at most MON_DIRECTORY_MAX_PAGES, so every number fits. */
        char cwhy[200];
        if (dir_counts(size, &unreserved, &unused, cwhy, sizeof cwhy) != 0)
        {
            snprintf(why, why_max, "DIRECTORY-STATISTICS: %s", cwhy);
            return -1;
        }
        largest = unused;
    }
    const int w = snprintf(buf, max,
                           "DIR INDEX %d : %s UNIT %d : %s\r\n"
                           "%s"
                           "      %lld PAGES UNRESERVED AND %lld PAGES UNUSED OUT OF %lld PAGES\r\n"
                           "      MAXIMUM UNUSED CONTIGUOUS AREA ON DIRECTORY %lld PAGES\r\n",
                           d->index, d->device, d->unit, d->name,
                           d->is_main ? "      (MAIN AND DEFAULT DIRECTORY)\r\n" : "", (long long)unreserved,
                           (long long)unused, (long long)size, (long long)largest);
    if (w < 0 || (size_t)w >= max)
        return no(why, why_max, "DIRECTORY-STATISTICS: a text this long");
    return w;
}

/* at_prompt: typed at the @ prompt (run_dirstat), where more was measured than through 70B (boots 129 and 185). */
static int dirstat_run(const char *params, bool at_prompt, char *why, size_t why_max)
{
    char dir[FIELD_MAX], out[FIELD_MAX];
    MonDirectoryInfo d;
    Fields f;
    const char *p = params ? params : "";
    memset(&f, 0, sizeof f);
    if (p[0] == DIRSTAT_ASKED)
    {
        /* the answers typed so far, after the marker: none, one, or both */
        const char *a = p + 1;
        if (*a == ',')
            a++;
        size_t commas = 0; /* command_ask puts a comma before each answer */
        for (const char *c = p + 1; *c; c++)
            commas += (*c == ',');
        if (commas == 0u)
        {
            snprintf(why, why_max, "%s", "DIRECTORY NAME: ");
            return MON_COMMAND_ASK;
        }
        if (commas == 1u)
        {
            snprintf(why, why_max, "%s", "OUTPUT FILE: ");
            return MON_COMMAND_ASK;
        }
        if (cut(a, &f) != 0 || f.n != 2)
            return no(why, why_max,
                      "DIRECTORY-STATISTICS through 70B: answers this "
                      "long or with a comma: not measured");
        upper(field(&f, 0), dir, sizeof dir);
        upper(field(&f, 1), out, sizeof out);
        if (out[0] == '\0')
            (void)snprintf(out, sizeof out, "%s", "TERMINAL"); /* DSTA: RETURN at OUTPUT FILE: */
    }
    else
    {
        while (*p == ' ')
            p++;
        if (*p == '\0')
        {
            snprintf(why, why_max, "%s", "DIRECTORY NAME: ");
            return MON_COMMAND_ASK;
        }
        if (cut(p, &f) != 0 || f.n != 2 || f.f[1][0] == '\0')
            return no(why, why_max,
                      "DIRECTORY-STATISTICS through 70B with other than a directory name and an "
                      "output file: not measured");
        upper(field(&f, 0), dir, sizeof dir);
        upper(field(&f, 1), out, sizeof out);
    }
    /* the output file first: not there is NO SUCH FILE NAME (DSTA), as for LIST-DIRECTORIES-ENTERED */
    const bool to_terminal = output_is_terminal(out);
    /* At the @ prompt (MHR15, boot 185): TERM was the terminal, LINE-PRINTER gave NO SUCH LOGICAL UNIT; through 70B
     * neither was measured. */
    if (at_prompt && strcasecmp(out, "LINE-PRINTER") == 0)
        return refuse(MON_ERR_NO_SUCH_LOGICAL_UNIT);
    if (to_terminal && strcmp(out, "TERMINAL") != 0 && !at_prompt)
        return no(
            why, why_max,
            "DIRECTORY-STATISTICS through 70B to another name for the terminal: not measured");
    if (!to_terminal)
    {
        char path[512], ftext[200];
        if (out[0] == '"' || strcasecmp(out, "LINE-PRINTER") == 0)
            return no(why, why_max,
                      "DIRECTORY-STATISTICS through 70B to a quoted name or the line printer: not "
                      "measured");
        if (mon_file_host_path(out, "SYMB", path, sizeof path, ftext, sizeof ftext) ==
                MON_ERR_NO_SUCH_FILE_NAME &&
            !mon_name_is_terminal(out))
            return refuse(MON_ERR_NO_SUCH_FILE_NAME);
    }
    /* A directory name of more than 16 characters: TOO LONG PARAMETER at the @ prompt (boot 129: 210691D04-XX-01DX,
     * 17 characters; the 16 of 210691D04-XX-01D printed the block). Through 70B not measured. */
    if (strlen(dir) > 16u)
    {
        if (at_prompt)
            return refuse(MON_ERR_TOO_LONG_PARAMETER);
        return no(why, why_max, "DIRECTORY-STATISTICS through 70B with a name of more than 16 characters: not measured");
    }
    const int n = mon_hf_dir_count();
    if (n < 0)
        return no(why, why_max, "DIRECTORY-STATISTICS: the host cannot list the directories");
    /* Two directories entered (nd-lang UST2.cmds, the UE floppy as the second): a full directory name printed that
     * directory's block alone; no name printed every directory's. Only the main directory's users are kept here
     * (USERS.JSON), so another directory's counts, and the list of all with more than one entered, stop by name. */
    if (n < 1)
        return no(why, why_max, "DIRECTORY-STATISTICS: no directory entered");
    /* A name is the start of a directory name: every entered directory whose name starts with it is listed (MHR10 on
     * lane 2, MON lane low's boot 151, 2026-12-26, two floppies entered, from the @ prompt: "2" and "21" printed both
     * floppies' blocks, "210691" and "211093" one each; "QQNONE,TERMINAL", which no name starts with, printed CR LF CR LF
     * and gave the @). A full name is its own start, as before. To an output file with no directory fitting, what is
     * written was not read back (boot 151's COPY-FILE back was the wrong way round), so that stops by name. */
    int fits = 0;
    MonDirectoryInfo e;
    for (int i = 0; i < n; i++)
    {
        if (mon_hf_dir_entry(i, &e) != 0)
            return no(why, why_max, "DIRECTORY-STATISTICS: the directory entry not read");
        if (strncmp(dir, e.name, strlen(dir)) == 0)
        {
            if (fits == 0)
                d = e;
            fits++;
        }
    }
    if (fits == 0)
    {
        /* To the terminal at the @ prompt: CR LF CR LF (boot 151 b151-session.log, the same start as a block);
         * through 70B not measured */
        if (to_terminal && at_prompt)
        {
            mon_command_put_text("\r\n\r\n");
            return MON_COMMAND_DONE;
        }
        if (to_terminal)
            return no(why, why_max,
                      "DIRECTORY-STATISTICS through 70B with no directory name starting with the name given: not "
                      "measured");
        /* At the @ prompt (MHR15, boot 185, b185-get/MHDS-B.TEMP): the file holds the two line ends the text starts
         * with, CR LF CR LF, and nothing else. */
        if (at_prompt)
        {
            static char empty[8];
            (void)snprintf(empty, sizeof empty, "%s", "\r\n\r\n");
            MonCommandLines el;
            memset(&el, 0, sizeof el);
            el.buf = empty; /* output_write adds the parity bit in place */
            el.n = 4u;
            el.cap = sizeof empty;
            const int er = output_write(out, &el, why, why_max);
            if (er == 0)
                return MON_COMMAND_DONE;
            if (er > 0)
                return refuse((uint32_t)er);
            return MON_COMMAND_NOT_SUPPORTED;
        }
        return no(why, why_max,
                  "DIRECTORY-STATISTICS to an output file with no directory name starting with the name given: what "
                  "is written is not measured");
    }
    (void)d;
    /* Every directory that fits, one block after the other after one CR LF CR LF (MON lane low's boot 129: PACK-ONE,
     * then the floppy). A block that cannot be made stops the whole command before anything is printed. */
    static char text[400 * 8];
    int w = snprintf(text, sizeof text, "%s", "\r\n\r\n");
    for (int i = 0; i < n; i++)
    {
        if (mon_hf_dir_entry(i, &e) != 0)
            return no(why, why_max, "DIRECTORY-STATISTICS: the directory entry not read");
        if (strncmp(dir, e.name, strlen(dir)) != 0)
            continue;
        const int b = dirstat_block(&e, text + w, sizeof text - (size_t)w, why, why_max);
        if (b < 0)
            return MON_COMMAND_NOT_SUPPORTED;
        w += b;
    }
    if (to_terminal)
    {
        mon_command_put_text(text);
        return MON_COMMAND_DONE;
    }
    MonCommandLines lines;
    memset(&lines, 0, sizeof lines);
    lines.buf = text; /* output_write adds the parity bit in place */
    lines.n = (size_t)w;
    lines.cap = sizeof text;
    const int r = output_write(out, &lines, why, why_max);
    if (r == 0)
        return MON_COMMAND_DONE;
    if (r > 0)
        return refuse((uint32_t)r);
    return MON_COMMAND_NOT_SUPPORTED;
}

static int dirstat_from_program(const char *params, char *why, size_t why_max)
{
    return dirstat_run(params, false, why, why_max);
}

/* DIRECTORY-STATISTICS typed at the @ prompt (MHR15, MON lane low's boots 129 and 185, lane 2, SYSTEM): the text of
 * the 70B form; DIRECTORY NAME: and OUTPUT FILE: asked when missing. An empty output file at the prompt was not
 * measured and stops by name. */
static int run_dirstat(const Fields* f, const char* text, char* why, size_t why_max)
{
    char line[2 * FIELD_MAX + 2];
    (void)text;
    if (f->n != 2 || field(f, 1)[0] == '\0')
        return no(why, why_max, "DIRECTORY-STATISTICS at the prompt with other than a directory name and an output "
                                "file: not measured");
    (void)snprintf(line, sizeof line, "%s,%s", field(f, 0), field(f, 1));
    return dirstat_run(line, true, why, why_max);
}

/* DELETE-USERS-FILES <file name>,<manual check?> through 70B, typed DELETE-USER-FILES (INSTALL-UNIQ gives it). Lane 2
 * (nd-lang probes MPBV, MPBY, MPBZ, docs/measurements/lane-b-round9-2026-12-14.md sections 3 and 5), A D T X as
 * loaded and P+1 after each:
 * - SYSTEM: QQVX,N with no file whose name starts QQVX printed nothing. QQV1,N with QQV1:TEMP and QQV12:TEMP there
 *   printed "FILE 99 : (PACK-ONE:SYSTEM)QQV1:TEMP;1" and took the N as its answer (kept), then asked
 *   "FILE 100 : (PACK-ONE:SYSTEM)QQV12:TEMP;1? " on the terminal and waited; Y deleted it. For SYSTEM the check is
 *   compulsory (ND-60.128.5 DELETE-USERS-FILES rule 2).
 * - RONNY, answer N: every own file whose name the given name abbreviates (COMPS, mon_sintran_comps), of any type,
 *   deleted with nothing printed: QQY1,N took QQY1:TEMP and QQY12:TEMP (an exact name does not stop the walk), QQZ,N
 *   took QQZ1:TEMP and QQZ2:TEMP, QQNONE,N took nothing. SYSTEM's files of the same names stayed.
 * - SYSTEM: !22D,N (INSTALL-UNIQ's own line, probe MPCA) printed CR LF, ILLEGAL CHARACTER IN PARAMETER, CR LF.
 * Not built, each stops by name: SYSTEM with files matching (the question per file on the terminal), another user
 * with an answer other than N or NO, a name with a user, directory, type or quotes, and other than two parameters.
 * A file the delete refuses (open, no access) stops by name too; the files before it are gone, as SINTRAN deletes
 * one by one. */
/* An answer typed at DELETE-USERS-FILES's question, spaces before and after taken off: 1 delete, 0 keep, -1 asked
 * again, -2 not measured. Lane 2 (nd-lang probes MPCC, MPCC2, lane B round 10,
 * docs/measurements/lane-b-round10-2026-12-14.md section 2): Y, y, YES and " Y" deleted; N, NO and RETURN alone
 * kept; X printed CR LF and "? " and read a new answer. The command processor matches the answer as a short form of
 * YES or NO (YESNO 040101B calls the abbreviation look-up ABLOO 035351B, NDInsight L07 carve
 * segments-ref/003-S3CP), so YE is taken as YES too. Every other answer stops by name: only X was measured of the
 * answers that are neither. */
/* A question a 70B door asks: its text, exactly as printed, in why. */
static int ask_text(char* why, size_t why_max, const char* text) {
    (void)snprintf(why, why_max, "%s", text);
    return MON_COMMAND_ASK;
}

static int delete_user_files_answer(const char* a, size_t len) {
    while (len > 0 && *a == ' ') {
        a++;
        len--;
    }
    while (len > 0 && a[len - 1] == ' ') len--;
    if (len == 0) return 0;
    char up[8];
    if (len >= sizeof up) return -2;
    for (size_t i = 0; i < len; i++) up[i] = (char)toupper((unsigned char)a[i]);
    up[len] = '\0';
    if (strncmp(up, "YES", len) == 0 && len <= 3u) return 1;
    if (strncmp(up, "NO", len) == 0 && len <= 2u) return 0;
    if (strcmp(up, "X") == 0) return -1;
    return -2;
}

/* DELETE-USERS-FILES through 70B with a question per file (nd-lang probes MPBV, MPCC, MPCC2, MPCD, lane B rounds 9
 * and 10, docs/measurements/lane-b-round10-2026-12-14.md sections 2 and 5). The files of user the name abbreviates,
 * in the order of their object index.
 * - SYSTEM (system true): the first file's line "FILE n : (PACK-ONE:SYSTEM)NAME:TYPE;1" is printed with no "? " and
 *   no CR LF, the line's own answer taken as its answer (N kept it, MPCC; Y deleted it, MPCD); each further file is
 *   asked.
 * - Another user with Y on the line (MANUAL CHECK yes, MPCD as RONNY): every file is asked, the first one too.
 * A question is "FILE n : (PACK-ONE:USER)NAME:TYPE;1? " on the terminal, the answer echoed with its RETURN as CR LF
 * (mon_call_line_read). A file is deleted when its answer is given, so after ESCAPE at a later question (USER BREAK
 * AT 2176B, command_ask) the earlier Y answers stay done (MPCC: QQC2 and QQC4 gone, QQC5 asked when ESCAPE came,
 * QQC6 never asked, kept). typed: the answers typed so far, separated by commas (command_ask adds each and calls
 * again), NULL before the first question. A kept file stays in the list, a deleted one leaves it, so the file the
 * newest answer is for is the one after the files kept so far. */
static int delete_user_files_ask(const char* user, bool system, const char* name, const char* type,
                                 const char* line_answer, const char* typed, char* why, size_t why_max) {
    MonFileListEntry list[256];
    size_t count = 0;
    char text[240], dwhy[200]; /* "FILE n : (PACK-ONE:USER)NAME:TYPE;1? ", user and name cut to fit */
    const int first = system ? delete_user_files_answer(line_answer, strlen(line_answer)) : 0;
    if (system && (first < 0 || line_answer[0] == '\0'))
        return no(why, why_max, "DELETE-USER-FILES through 70B as SYSTEM with files matching and an answer on the "
                                "line other than Y, YES, N or NO: not measured");
    if (mon_file_list(user, name, type, list, sizeof list / sizeof list[0], &count, why, why_max) != 0)
        return MON_COMMAND_NOT_SUPPORTED;
    if (count == 0 && !system)
        return no(why, why_max, "DELETE-USER-FILES through 70B with a manual check and no file matching: not measured");
    if (count == 0) return MON_COMMAND_DONE;
    size_t kept = system && first == 0 ? 1u : 0u; /* SYSTEM's first file, kept by the line's N */
    if (typed == NULL) {
        if (system) {
            (void)snprintf(text, sizeof text, "FILE %u : (PACK-ONE:%.63s)%.99s;1", list[0].object_index, user,
                           list[0].name_type);
            mon_command_put_text(text);
            if (first == 1) {
                (void)snprintf(text, sizeof text, "(%.63s)%.99s", user, list[0].name_type);
                if (mon_file_delete(text, dwhy, sizeof dwhy) != 0)
                    return no(why, why_max, "DELETE-USER-FILES through 70B: a file the delete refused: not measured");
                for (size_t i = 1; i < count; i++) list[i - 1] = list[i];
                count--;
            }
        }
    } else {
        /* every answer before the newest one decided a file (or was asked again) */
        const char* p = typed;
        for (;;) {
            const char* comma = strchr(p, ',');
            const size_t len = comma ? (size_t)(comma - p) : strlen(p);
            const int a = delete_user_files_answer(p, len);
            if (a == -2)
                return no(why, why_max, "DELETE-USER-FILES through 70B: an answer other than Y, YES, N, NO, RETURN or "
                                        "X: not measured");
            if (comma == NULL) {
                if (kept >= count)
                    return no(why, why_max, "DELETE-USER-FILES through 70B: an answer with no file left to ask about");
                if (a == -1) return ask_text(why, why_max, "\r\n? ");
                if (a == 1) {
                    (void)snprintf(text, sizeof text, "(%.63s)%.99s", user, list[kept].name_type);
                    if (mon_file_delete(text, dwhy, sizeof dwhy) != 0)
                        return no(why, why_max, "DELETE-USER-FILES through 70B: a file the delete refused: not "
                                                "measured");
                    for (size_t i = kept + 1; i < count; i++) list[i - 1] = list[i];
                    count--;
                } else {
                    kept++;
                }
                break;
            }
            if (a == 0) kept++;
            p = comma + 1;
        }
    }
    if (kept >= count) return MON_COMMAND_DONE;
    (void)snprintf(text, sizeof text, "FILE %u : (PACK-ONE:%.63s)%.99s;1? ", list[kept].object_index, user,
                   list[kept].name_type);
    return ask_text(why, why_max, text);
}

/* DELETE-USER-FILES NAME[:TYPE] A1 A2 ... with the answers on the line, separated by spaces, as NEW-SYSTEM gives it
 * ("DELETE-USER-FILES FMAC:PROG Y Y Y Y Y Y Y Y"). Measured as SYSTEM only (nd-lang probe M317D through 317B, MON lane
 * low's boot 21, 2026-12-25): each matching file in the order of its object index gets its line
 * "FILE n : (PACK-ONE:SYSTEM)NAME:TYPE;1" with no "? " and no line end, and the next answer on the line decides it:
 * Y deletes it, N keeps it (QQH:PROG Y N Y kept QQH2). Answers left over after the last file are taken with no
 * message (QQJ:PROG with five answers and two files). Back at P+1. Not measured, so stopped by name: another user,
 * fewer answers than files, an answer other than Y, YES, N or NO, and no file matching. */
static int delete_user_files_line_answers(const char* line, char* why, size_t why_max) {
    if (strcasecmp(mon_config_get_current_user(), "SYSTEM") != 0)
        return no(why, why_max, "DELETE-USER-FILES through 70B by a user other than SYSTEM with answers on the line: "
                                "not measured");
    char name[FIELD_MAX], type[FIELD_MAX] = "", text[240], dwhy[200], word[FIELD_MAX];
    int answers[64];
    size_t n_answers = 0;
    bool first_word = true;
    name[0] = '\0';
    for (const char* p = line;;) {
        while (*p == ' ') p++;
        if (*p == '\0') break;
        size_t k = 0;
        while (*p && *p != ' ') {
            if (k + 1u >= sizeof word)
                return no(why, why_max, "DELETE-USER-FILES through 70B with a word on the line this long");
            word[k++] = *p++;
        }
        word[k] = '\0';
        if (first_word) {
            upper(word, name, sizeof name);
            first_word = false;
            continue;
        }
        if (n_answers >= sizeof answers / sizeof answers[0])
            return no(why, why_max, "DELETE-USER-FILES through 70B with this many answers on the line");
        answers[n_answers] = delete_user_files_answer(word, k);
        if (answers[n_answers] < 0)
            return no(why, why_max, "DELETE-USER-FILES through 70B with an answer on the line other than Y, YES, N "
                                    "or NO: not measured");
        n_answers++;
    }
    if (name[0] == '\0' || strpbrk(name, "();\"!") != NULL)
        return no(why, why_max, "DELETE-USER-FILES through 70B with answers on the line and a user, directory, "
                                "version, quotes or '!' in the name: not measured");
    char* colon = strchr(name, ':');
    if (colon != NULL) {
        if (strchr(colon + 1, ':') != NULL || colon == name || colon[1] == '\0')
            return no(why, why_max, "DELETE-USER-FILES through 70B with a type in the name: measured only as "
                                    "NAME:TYPE");
        (void)snprintf(type, sizeof type, "%s", colon + 1);
        *colon = '\0';
    }
    MonFileListEntry list[256];
    size_t count = 0;
    if (mon_file_list("SYSTEM", name, type, list, sizeof list / sizeof list[0], &count, why, why_max) != 0)
        return MON_COMMAND_NOT_SUPPORTED;
    if (count == 0)
        return no(why, why_max, "DELETE-USER-FILES through 70B with answers on the line and no file matching: not "
                                "measured");
    if (count > n_answers)
        return no(why, why_max, "DELETE-USER-FILES through 70B with fewer answers on the line than files: not "
                                "measured");
    for (size_t i = 0; i < count; i++) {
        (void)snprintf(text, sizeof text, "FILE %u : (PACK-ONE:SYSTEM)%.99s;1", list[i].object_index,
                       list[i].name_type);
        mon_command_put_text(text);
        if (answers[i] == 1) {
            (void)snprintf(text, sizeof text, "(SYSTEM)%.99s", list[i].name_type);
            if (mon_file_delete(text, dwhy, sizeof dwhy) != 0)
                return no(why, why_max, "DELETE-USER-FILES through 70B: a file the delete refused: not measured");
        }
    }
    return MON_COMMAND_DONE;
}

static int delete_user_files_from_program(const char* params, char* why, size_t why_max) {
    Fields f;
    char name[FIELD_MAX], answer[FIELD_MAX], path[600], text[200], head[200];
    /* The name and the line's answer; after a second comma come the answers typed at the questions
     * (command_ask adds each, the call is made again). */
    const char* all = params ? params : "";
    const char* c1 = strchr(all, ',');
    const char* c2 = c1 ? strchr(c1 + 1, ',') : NULL;
    const char* typed = c2 ? c2 + 1 : NULL;
    const size_t hlen = c2 ? (size_t)(c2 - all) : strlen(all);
    if (hlen >= sizeof head) return no(why, why_max, "DELETE-USER-FILES through 70B with a line this long");
    memcpy(head, all, hlen);
    head[hlen] = '\0';
    memset(&f, 0, sizeof f);
    /* Only a file name on the line (no comma): the manual check left out. mon_command_ask_params_nd100 keeps such a
     * line with an empty field after the name, so the answers typed later come after a second comma. */
    const bool name_only = c1 == NULL;
    /* Spaces with no comma and more than two words: the answers on the line (NEW-SYSTEM's form). Read on its own,
     * since NEW-SYSTEM gives more words (eight answers) than a Fields holds. */
    if (name_only && typed == NULL) {
        const char* w = head;
        int words = 0;
        while (*w) {
            while (*w == ' ') w++;
            if (*w == '\0') break;
            words++;
            while (*w && *w != ' ') w++;
        }
        if (words > 2) return delete_user_files_line_answers(head, why, why_max);
    }
    if (cut(head, &f) != 0 || f.n < 1 || f.n > 2 || (f.n == 1 && !name_only) || f.f[0][0] == '\0')
        return no(why, why_max, "DELETE-USER-FILES through 70B with other than a file name and an answer: not "
                                "measured");
    upper(field(&f, 0), name, sizeof name);
    if (f.n == 2) {
        upper(field(&f, 1), answer, sizeof answer);
    } else {
        answer[0] = '\0';
    }
    const bool system = strcasecmp(mon_config_get_current_user(), "SYSTEM") == 0;
    if (typed == NULL && !name_only && answer[0] == '\0')
        return no(why, why_max, "DELETE-USER-FILES through 70B with an empty manual-check field after a comma: not "
                                "measured");
    /* NAME:TYPE (probe MPEC case 04, SYSTEM, QQE1:TEMP,N): only that type's files, the first one's line printed
     * as for a name alone. A user, directory, version or quotes were not measured. */
    char type[FIELD_MAX] = "";
    char spec[FIELD_MAX];
    (void)snprintf(spec, sizeof spec, "%s", name);
    if (strpbrk(name, "();\"") != NULL)
        return no(why, why_max, "DELETE-USER-FILES through 70B with a user, directory, version or quotes in the "
                                "name: not measured");
    char* colon = strchr(name, ':');
    if (colon != NULL) {
        /* Another user's NAME:TYPE N (lane 2, MON lane low 2026-12-22, ~/laneB-keep/qdel2, as USER-ENVIRONMENT):
         * only that name's files of that type deleted, nothing printed; a type with a manual check Y was not
         * measured for such a user. */
        if (strchr(colon + 1, ':') != NULL || colon == name || colon[1] == '\0')
            return no(why, why_max, "DELETE-USER-FILES through 70B with a type in the name: measured only as "
                                    "NAME:TYPE");
        (void)snprintf(type, sizeof type, "%s", colon + 1);
        *colon = '\0';
    }
    if (system) {
        /* INSTALL-UNIQ's line DELETE-USER-FILES !22D,N (probe MPCA, section 6): CR LF, ILLEGAL CHARACTER IN
         * PARAMETER, CR LF. Only '!' was measured; other characters go to the look-up below. */
        if (strchr(name, '!') != NULL) return refuse(MON_ERR_ILLEGAL_CHARACTER);
        const int r = mon_file_host_path(spec, "", path, sizeof path, text, sizeof text);
        if (r == MON_ERR_NO_SUCH_FILE_NAME) {
            if (answer[0] == '\0')
                return no(why, why_max, "DELETE-USER-FILES through 70B as SYSTEM with no manual-check field and no "
                                        "file matching: not measured");
            return MON_COMMAND_DONE; /* no file matches: nothing printed */
        }
        /* No manual-check field (probe MPEC case 05, SYSTEM, QQE): every file asked, the first one too, as for
         * another user with Y. */
        if (answer[0] == '\0') return delete_user_files_ask("SYSTEM", false, name, type, answer, typed, why, why_max);
        return delete_user_files_ask("SYSTEM", true, name, type, answer, typed, why, why_max);
    }
    if (answer[0] == '\0')
        return no(why, why_max, "DELETE-USER-FILES through 70B by a user other than SYSTEM with no manual-check "
                                "field: not measured");
    if (delete_user_files_answer(answer, strlen(answer)) == 1) {
        if (type[0] != '\0')
            return no(why, why_max, "DELETE-USER-FILES through 70B by a user other than SYSTEM with a type and a "
                                    "manual check: not measured");
        /* MANUAL CHECK yes: every file asked (probe MPCD as RONNY) */
        char me[64];
        const char* cu = mon_config_get_current_user();
        size_t k = 0;
        for (; cu && cu[k] && k + 1 < sizeof me; k++) me[k] = (char)toupper((unsigned char)cu[k]);
        me[k] = '\0';
        return delete_user_files_ask(me, false, name, type, answer, typed, why, why_max);
    }
    if (typed != NULL)
        return no(why, why_max, "DELETE-USER-FILES through 70B by a user other than SYSTEM with answers typed after "
                                "N: not measured");
    if (strcmp(answer, "N") != 0 && strcmp(answer, "NO") != 0)
        return no(why, why_max, "DELETE-USER-FILES through 70B by a user other than SYSTEM with a manual check: "
                                "not measured");
    /* The own folder: the host path of a name in it, cut at its last separator. */
    if (mon_translate_path(name, NULL, path, sizeof path) != 0)
        return no(why, why_max, "DELETE-USER-FILES through 70B: the user's folder not found");
    char* slash = strrchr(path, '/');
    if (slash == NULL) return no(why, why_max, "DELETE-USER-FILES through 70B: the user's folder not found");
    *slash = '\0';
    MonHostName* names = NULL;
    size_t count = 0;
    const int lr = mon_hf_names(path, &names, &count);
    if (lr < 0) return no(why, why_max, "DELETE-USER-FILES through 70B: the user's folder not read");
    for (size_t i = 0; i < count; i++) {
        const char* const dname = names[i];
        if (dname[0] == '.' || mon_xat_is_side_file(dname)) continue;
        char have[128], spec[200];
        const char* dot = strrchr(dname, '.');
        const size_t nlen = dot ? (size_t)(dot - dname) : strlen(dname);
        if (nlen == 0 || nlen >= sizeof have) continue;
        memcpy(have, dname, nlen);
        have[nlen] = '\0';
        if (mon_sintran_comps(name, have) == 0) continue;
        /* NAME:TYPE: that type only, the whole type as written (only an exact type was measured) */
        if (type[0] != '\0' && (dot == NULL || strcasecmp(dot + 1, type) != 0)) continue;
        (void)snprintf(spec, sizeof spec, "%s:%s", have, dot ? dot + 1 : "");
        const int d = mon_file_delete(spec, text, sizeof text);
        if (d != 0) {
            mon_hf_names_free(names);
            return no(why, why_max, "DELETE-USER-FILES through 70B: a matching file the delete refused: not "
                                    "measured");
        }
    }
    mon_hf_names_free(names);
    return MON_COMMAND_DONE;
}

static int run_enter(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)f;
    return mon_command_enter(text, why, why_max);
}

static int run_clear_password(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)f;
    return mon_command_clear_password(text, why, why_max);
}

/* ---- SET-TERMINAL-TYPE, GET-TERMINAL-TYPE ---- */

/* A decimal number with an optional minus sign. False: ILLEGAL PARAMETER (X, LIST). */
static bool decimal(const char* s, long* value) {
    char* end;
    const bool neg = s[0] == '-';
    const size_t n = strlen(s + (neg ? 1 : 0));
    if (n == 0 || n > 9u || strspn(s + (neg ? 1 : 0), "0123456789") != n) return false;
    *value = strtol(s, &end, 10);
    return true;
}

/* A number as S3CP's CLPAR reads it with decimal the default (s3cp_clpar_number, 'D'): no ending or a D ending is
 * decimal, a B ending octal. Measured in ENABLE-TERMINATION-HANDLING on lane 2: 1D and 36D (boot 690); 39, 39D, 47,
 * 15, 8 and 17 decimal, 17B, 1B and 15B octal (boot 710, row MHR-ETHB). False when CLPAR refuses the text (for
 * example 9B, NOT OCTAL NUMBER); what this command prints then was not measured. */
static bool decimal_or_d(const char* s, long* value) {
    S3cpOut out;
    if (s3cp_clpar_number(s, 'D', &out) != S3CP_OK) return false;
    *value = (long)out.value;
    return true;
}

/* The terminal a command names: 0 and *t; 1 refused and printed. Empty: the own terminal. A number
 * that is not decimal is printed with an empty line on both sides, one of no terminal (0, -1, 5,
 * 999) with none. The terminals are those of the system's list
 * (mon_system_set_terminals); *t NULL: one that no session has. */
static int terminal_of_end(const char* text, MonSession** t, const char* end);

static int terminal_of(const char* text, MonSession** t) {
    return terminal_of_end(text, t, "\r\n");
}

/* The same, the text of no terminal followed by end: CR LF at the @ prompt, nothing from a program
 * (DISABLE-ESCAPE-FUNCTION,2 by 317B and 70B from an ND-100 program printed "ILLEGAL PARAMETER" with no
 * CR LF on lane 2: nd-lang docs/measurements/escape-function-2026-12-10.md section 2). */
static int terminal_of_end(const char* text, MonSession** t, const char* end) {
    long n;
    *t = mon_session();
    if (text[0] == '\0') return 0;
    if (!decimal(text, &n)) {
        mon_print_error_text(MON_ERR_ILLEGAL_PARAMETER);   /* refuse_framed at the @ prompt */
        mon_command_put_text(end);
        return 1;
    }
    if (n == (long)mon_session()->terminal_no) return 0;
    for (MonSession* o = mon_system()->sessions; o; o = o->next) {
        if ((long)o->terminal_no == n) {
            *t = o;
            return 0;
        }
    }
    if (n > 0 && n <= 03777 && is_terminal((uint32_t)n)) {
        *t = NULL;   /* a terminal nobody uses */
        return 0;
    }
    mon_command_put_text("ILLEGAL PARAMETER");
    mon_command_put_text(end);
    return 1;
}

/* The terminal number is checked before TERMINAL TYPE: is asked: CSTTY 075302B reads it (AGPAR 035705B) and finds
 * its datafield (LOGPH 010376B) before it reads the type (GPAR 035720B at 075342B). Measured on lane 2: SET-TERMINAL-TYPE
 * LIST is refused with no question, and SET-TERMINAL-TYPE,103 and SET-TERMINAL-TYPE 103 (103 the terminal number,
 * no such terminal) print ILLEGAL PARAMETER with no question (nd-lang
 * docs/measurements/set-terminal-type-forms-2026-12-09.md). */
static int check_terminal(const Fields* f, const char* text, char* why, size_t why_max) {
    MonSession* t;
    (void)text; (void)why; (void)why_max;
    if (f->n > 0 && terminal_of(f->f[0], &t) != 0) return MON_COMMAND_DONE;
    return MON_COMMAND_ASK;
}

static int run_set_terminal_type(const Fields* f, const char* text, char* why, size_t why_max) {
    MonSession* t;
    long type = 0;
    (void)text;
    if (terminal_of(field(f, 0), &t) != 0) return MON_COMMAND_DONE;
    if (field(f, 1)[0] && !decimal(f->f[1], &type)) return refuse_framed(MON_ERR_ILLEGAL_PARAMETER);
    if (type < -1 || type > 65536) return no(why, why_max, "a terminal type outside -1 to 65536");
    if (t != mon_session()) {
        /* Another terminal (nd-lang docs/measurements/set-terminal-type-other-2026-12-09.md, lane 2 STA1 and
         * STA2): refused for every user but SYSTEM; SYSTEM sets it, used or not (36, 39, 880: GET gave it back),
         * in the same records MON 17B of another device writes (mon_17B set_other). User RT: not measured. */
        if (strcmp(mon_session()->user, "RT") == 0)
            return no(why, why_max, "SET-TERMINAL-TYPE of another terminal by user RT");
        if (strcmp(mon_session()->user, "SYSTEM") != 0) return refuse_framed(MON_ERR_NOT_AUTHORIZED);
        if (t) {
            (void)mon_terminal_type_of_set(t->terminal_no, (int32_t)(int16_t)(uint16_t)type);
        } else {
            long n = 0;
            (void)decimal(field(f, 0), &n);   /* terminal_of took it: a terminal of the system */
            (void)mon_terminal_type_free_set((uint32_t)n, (int32_t)(int16_t)(uint16_t)type);
        }
        mon_command_put_text("\r\n");
        return MON_COMMAND_DONE;
    }
    mon_set_terminal_type(1u, (int32_t)(int16_t)(uint16_t)type); /* 65536 gave 0, 65535 gave -1 */
    mon_command_put_text("\r\n");
    return MON_COMMAND_DONE;
}

static int run_get_terminal_type(const Fields* f, const char* text, char* why, size_t why_max) {
    MonSession* t;
    char line[64];
    long type;
    (void)text; (void)why; (void)why_max;
    if (terminal_of(field(f, 0), &t) != 0) return MON_COMMAND_DONE;
    if (t) {
        type = (int16_t)mon_terminal_type_free(t->terminal_no);
    } else {
        /* nobody there: 0 (36, 48, 768 on lane 2), or what SYSTEM set (SET-TERMINAL-TYPE 36,53, MON 17B) */
        long n = 0;
        (void)decimal(field(f, 0), &n);
        type = (int16_t)mon_terminal_type_free((uint32_t)n);
    }
    /* "TERMINAL TYPE:      53", "TERMINAL TYPE:  -    1" */
    snprintf(line, sizeof line, "\r\nTERMINAL TYPE:  %c%5ld\r\n", type < 0 ? '-' : ' ',
             type < 0 ? -type : type);
    mon_command_put_text(line);
    return MON_COMMAND_DONE;
}

/* SET-TERMINAL-TYPE and GET-TERMINAL-TYPE through 70B from an ND-100 program, the own terminal (nd-lang probe MSTT,
 * lane 2, SYSTEM on terminal 1, docs/measurements/set-terminal-type-70b-lane2-2026-12-19.md; the UE installer gives
 * 'SET-TERMINAL-TYPE,,53', sintranx BUGS S116). params begin with the separator after the name. Measured:
 *   SET ',,53' set 53 and ',,0' set 0, ' ,,7' set 0 (the type is the empty field between the commas, as at the
 *   prompt: set-terminal-type-forms-2026-12-09.md); nothing printed, back at P+1;
 *   GET ',' printed CR LF and "TERMINAL TYPE:      53", no CR LF after it.
 * Not measured, so stopped by name: a terminal number, another form of the line, a type that is not decimal. */
static int set_terminal_type_from_program(const char* params, char* why, size_t why_max) {
    Fields f;
    long type = 0;
    const char* p = params ? params : "";
    memset(&f, 0, sizeof f);
    if (*p != ',' && *p != ' ')
        return no(why, why_max, "SET-TERMINAL-TYPE from a program with no separator after the name (not measured)");
    p++;
    if (cut(p, &f) != 0 || f.n < 2 || f.n > 3 || f.f[0][0] != '\0')
        return no(why, why_max, "SET-TERMINAL-TYPE from a program with a terminal number, or another form than "
                                "',,TYPE' and ' ,,TYPE' (not measured)");
    if (f.f[1][0] && !decimal(f.f[1], &type))
        return no(why, why_max, "SET-TERMINAL-TYPE from a program with a type that is not a decimal number "
                                "(not measured)");
    if (type < -1 || type > 65536) return no(why, why_max, "a terminal type outside -1 to 65536");
    mon_set_terminal_type(1u, (int32_t)(int16_t)(uint16_t)type);
    return MON_COMMAND_DONE;
}

static int get_terminal_type_from_program(const char* params, char* why, size_t why_max) {
    MonSession* t;
    char line[64];
    long type;
    if (!params || strcmp(params, ",") != 0)
        return no(why, why_max, "GET-TERMINAL-TYPE from a program in another form than 'GET-TERMINAL-TYPE,' "
                                "(not measured)");
    if (terminal_of("", &t) != 0 || !t) return no(why, why_max, "the own terminal is not found");
    type = (int16_t)mon_terminal_type_free(t->terminal_no);
    snprintf(line, sizeof line, "\r\nTERMINAL TYPE:  %c%5ld", type < 0 ? '-' : ' ', type < 0 ? -type : type);
    mon_command_put_text(line);
    return MON_COMMAND_DONE;
}

/* ---- LOAD-BINARY, PLACE-BINARY, GOTO-USER (mon_binary.c) ---- */

static int run_load_binary(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)text;
    return mon_binary_read(field(f, 0), true, why, why_max);
}

static int run_place_binary(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)text;
    return mon_binary_read(field(f, 0), false, why, why_max);
}

/* An empty field, typed or as the answer, is the default (lane 2: GOTO-USER , and an empty answer
 * to NUMBER (OCT): both ran from 144330B). */
static int run_goto_user(const Fields* f, const char* text, char* why, size_t why_max) {
    const char* t = field(f, 0);
    (void)text;
    return mon_binary_goto(t, why, why_max);
}

/* ---- STOP-TERMINAL ---- */

/* STOP-TERMINAL <terminal number>, as SINTRAN III VSX/500 L answered on lane 2 (nd-lang
 * docs/measurements/stop-terminal-2026-12-09.md, command file STT1, as LANE2, RT and SYSTEM on the console,
 * terminal 1; and nd-lang docs/measurements/log-in-out-2026-12-02.md section 5, LANE3 and RT with the other
 * terminal logged in):
 *   a number that is no terminal (5, 4000) and the empty field (",")   CR LF "NO TERMINAL" CR LF, every user;
 *   a word (X)                                                         CR LF "ILLEGAL PARAMETER" CR LF CR LF;
 *   a terminal nobody is logged in on (36, 39)                         CR LF, every user;
 *   the own terminal, a user other than SYSTEM (LANE2 and RT on 1)     CR LF and nothing happens;
 *   another terminal with a user logged in, a user other than SYSTEM   CR LF "YOU ARE NOT AUTHORIZED TO DO THIS"
 *                                                                      CR LF CR LF (RT too, where the manual
 *                                                                      ND-60.128.5 rule 1 says RT may).
 * Stopped by name: SYSTEM stopping a terminal with a user on it (SINTRAN logs that user out, " *** ABORTED BY
 * SYSTEM ***" there; not built), SYSTEM on its own terminal (the ...WAIT and ESCOFF question; not built), a
 * terminal at ENTER, a negative number and an empty answer to the question (not measured). */
static int run_stop_terminal(const Fields* f, const char* text, char* why, size_t why_max) {
    const char* t = field(f, 0);
    const bool system = strcmp(mon_session()->user, "SYSTEM") == 0;
    long n = 0;
    (void)text;
    if (t[0] == '\0') {
        if (f->answered & 1u)
            return no(why, why_max, "STOP-TERMINAL with an empty answer to TERMINAL NUMBER: (not measured)");
        mon_command_put_text("\r\nNO TERMINAL\r\n");   /* STOP-TERMINAL , */
        return MON_COMMAND_DONE;
    }
    if (!decimal(t, &n)) return refuse_framed(MON_ERR_ILLEGAL_PARAMETER);
    if (n < 0) return no(why, why_max, "STOP-TERMINAL with a negative number (not measured)");
    if (n == (long)mon_session()->terminal_no) {
        if (system)
            return no(why, why_max, "STOP-TERMINAL of its own terminal by SYSTEM (the ESCOFF question): not built");
        mon_command_put_text("\r\n");
        return MON_COMMAND_DONE;
    }
    for (MonSession* o = mon_system()->sessions; o; o = o->next) {
        if ((long)o->terminal_no != n) continue;
        if (o->logging_in) return no(why, why_max, "STOP-TERMINAL of a terminal at ENTER (not measured)");
        if (!system) return refuse_framed(MON_ERR_NOT_AUTHORIZED);
        return no(why, why_max, "STOP-TERMINAL of a terminal with a user logged in, by SYSTEM: not built");
    }
    if (n > 0 && n <= 03777 && is_terminal((uint32_t)n)) {
        mon_command_put_text("\r\n");   /* nobody logged in there: nothing to stop */
        return MON_COMMAND_DONE;
    }
    mon_command_put_text("\r\nNO TERMINAL\r\n");
    return MON_COMMAND_DONE;
}

/* ---- LIST-USERS, CREATE-USER, HELP ---- */

/* A user name parameter: the PACK-ONE: before it taken off. 0; 021B for a quote, a bracket or
 * '_'; 1 for another directory; MON_NAME_NOT_MEASURED with why for another character. */
enum { USER_OTHER_DIRECTORY = -100, USER_NOT_MEASURED = -101 };
static int user_param(const char* text, char* name, size_t size, char* why, size_t why_max) {
    const char* colon = strchr(text, ':');
    /* TST_C and TST.E: ILLEGAL CHARACTER IN PARAMETER (CREATE-USER, lane 2 2026-12-03) */
    if (strpbrk(text, "\"()_.")) return MON_ERR_ILLEGAL_CHARACTER;
    if (colon) {
        if ((size_t)(colon - text) != 8u || strncasecmp(text, "PACK-ONE", 8u) != 0)
            return USER_OTHER_DIRECTORY;
        text = colon + 1;
    }
    for (const char* q = text; *q; q++) {
        if (!isalnum((unsigned char)*q) && *q != '-') {
            (void)no(why, why_max, "a character other than A-Z, 0-9 and - in a user name");
            return USER_NOT_MEASURED;
        }
    }
    upper(text, name, size);
    return 0;
}

static int run_list_users(const Fields* f, const char* text, char* why, size_t why_max) {
    char want[FIELD_MAX], name[64], line[128];
    const char* out = field(f, 1);
    unsigned dir, index;
    int r;
    (void)text;
    r = user_param(field(f, 0), want, sizeof want, why, why_max);
    if (r == USER_NOT_MEASURED) return MON_COMMAND_NOT_SUPPORTED;
    if (r > 0) return refuse((uint32_t)r);
    const bool to_file = out[0] && !output_is_terminal(out);   /* ,, and an empty answer: the terminal */
    MonCommandLines lines = {0};
    if (r == USER_OTHER_DIRECTORY) goto listed;   /* NODIR:LANE2 printed nothing; to a file: an empty file */
    if (!mon_config_get_user_at(0, name, sizeof name))
        return no(why, why_max, "the SINTRAN root has no readable " MON_CONFIG_USER_FILE);
    for (unsigned i = 0; i <= 255u; i++) {   /* in the order of the user file's slots */
        for (size_t k = 0; mon_config_get_user_at(k, name, sizeof name); k++) {
            if (!mon_config_get_user_index(name, &dir, &index) || dir != 0u || index != i) continue;
            upper(name, name, sizeof name);
            if (want[0] && !mon_command_fits(want, strlen(want), name)) continue;
            snprintf(line, sizeof line, "USER %u : PACK-ONE:%s\r\n", index, name);
            mon_command_put_line(to_file ? &lines : NULL, line);
        }
    }
listed:
    if (to_file) {
        r = output_write(out, &lines, why, why_max);
        free(lines.buf);
        if (r < 0) return MON_COMMAND_NOT_SUPPORTED;
        if (r > 0) return refuse((uint32_t)r);
    }
    return MON_COMMAND_DONE;
}

/* LIST-USERS through 70B from an ND-100 program (the UE installer's FIND_NO_USERS, UE-INSTAL-EN-C02:COM line 2244:
 * "LIST-USERS ,<file>"). nd-lang probe MUE1 cases 14 and 15 on lane 2, SYSTEM (docs/measurements/
 * ue-installer-commands-lane2-2026-12-21.md section 1): ",TERMINAL" printed USER n : PACK-ONE:NAME CR LF for each
 * user with no blank line before, as at the @ prompt; to a quoted new file the same bytes and nothing on the
 * terminal; P+1. So the @ prompt's listing (run_list_users). A user name: nd-lang probe M317L through 317B on lane 2,
 * SYSTEM (MON lane low's boot 34, seven cases): PACK-ONE:SYSTEM, SYSTEM and SYS each printed USER 0 : PACK-ONE:SYSTEM
 * CR LF, no blank line before; no such user printed nothing; to a new file the same text, and with no user matching
 * an empty file; P+1 - the @ prompt's named listing too. Not measured through 70B, so stopped by name: other than two
 * parameters, and no output file. */
static int list_users_from_program(const char *params, char *why, size_t why_max)
{
    Fields f;
    memset(&f, 0, sizeof f);
    if (cut(params ? params : "", &f) != 0 || f.n != 2 || field(&f, 1)[0] == '\0')
        return no(why, why_max,
                  "LIST-USERS through 70B with other than a name and an output file: not "
                  "measured");
    return run_list_users(&f, NULL, why, why_max);
}

static int run_create_user(const Fields* f, const char* text, char* why, size_t why_max);

/* CREATE-USER through 317B or 70B from an ND-100 program (INSTALL-UNIQ gives CREATE-USER DIALOG-SYS). Lane 2, SYSTEM
 * (nd-lang probe MPEF, docs/measurements/317b-lane2-2026-12-17.md), each back at P+1 with A D T X as loaded:
 * QQCU-SYS (not there) made the user and printed nothing; the same again printed CR LF, USER ALREADY EXISTS, CR LF;
 * QQCU-SYS2,X made QQCU-SYS2 and printed nothing (the second parameter passed over, as at the @ prompt). The user is
 * made as at the @ prompt (run_create_user, mon_config_create_user). Not measured from a program, so stopped by name:
 * a user other than SYSTEM, no name (the @ prompt asks USER NAME:), a name with a character other than A-Z, 0-9 and
 * -, a directory before the name, and a name longer than 16 characters. */
static int create_user_from_program(const char* params, char* why, size_t why_max) {
    Fields f;
    memset(&f, 0, sizeof f);
    if (strcmp(mon_session()->user, "SYSTEM") != 0)
        return no(why, why_max, "CREATE-USER through 70B or 317B by a user other than SYSTEM: not measured");
    if (cut(params ? params : "", &f) != 0 || f.n < 1 || field(&f, 0)[0] == '\0')
        return no(why, why_max, "CREATE-USER through 70B or 317B with no user name: not measured");
    const char* name = field(&f, 0);
    const size_t len = strlen(name);
    if (len > 16u || strspn(name, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-") != len)
        return no(why, why_max, "CREATE-USER through 70B or 317B with a name not measured from a program (a "
                                "directory, a character other than A-Z, 0-9 and -, or more than 16 characters)");
    return run_create_user(&f, NULL, why, why_max);
}

static int run_create_user(const Fields* f, const char* text, char* why, size_t why_max) {
    char name[FIELD_MAX];
    int r;
    (void)text;
    /* LANE2: refused with a name, and after USER NAME: was asked; parameters after the name
     * (PACK-ONE, NODIR, X) were passed over */
    if (strcmp(mon_session()->user, "SYSTEM") != 0) return refuse(MON_ERR_NOT_AUTHORIZED);
    r = user_param(field(f, 0), name, sizeof name, why, why_max);
    if (r == USER_NOT_MEASURED) return MON_COMMAND_NOT_SUPPORTED;
    if (r == USER_OTHER_DIRECTORY)
        return no(why, why_max, "CREATE-USER with another directory than PACK-ONE");
    if (r) return refuse((uint32_t)r);
    /* SYSTEM, USER NAME: answered with a bare RETURN: nothing printed, back at @ (lane 2
     * 2026-12-04, sintranx fourth.corpus) */
    if (name[0] == '\0') return MON_COMMAND_DONE;
    if (strlen(name) > 16u) return refuse(MON_ERR_TOO_LONG_PARAMETER);
    r = mon_config_create_user(name, why, why_max);
    if (r < 0) return MON_COMMAND_NOT_SUPPORTED;
    return r ? refuse((uint32_t)r) : MON_COMMAND_DONE;
}

/* ---- GIVE-USER-SPACE, TAKE-USER-SPACE, DELETE-USER (SYSTEM only) ----
 * Measured on lane 2: docs/measurements/user-commands-and-mode-crlf-2026-12-03.md sections 3 and 4. */

/* An ordinary user: USER NAME: is asked, then YOU ARE NOT AUTHORIZED TO DO THIS (GIVE-USER-SPACE,
 * DELETE-USER bare forms); with a name given, the refusal at once. */
static int system_only(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)text; (void)why; (void)why_max;
    if (f->n > 0 && strcmp(mon_session()->user, "SYSTEM") != 0) return refuse(MON_ERR_NOT_AUTHORIZED);
    return MON_COMMAND_ASK;
}

/* The user a GIVE-USER-SPACE, TAKE-USER-SPACE or DELETE-USER names: 0 and the name; > 0 an error
 * code that was printed (ILLEGAL CHARACTER, AMBIGUOUS, NO SUCH USER NAME); < 0 a form not measured. */
static int named_user(const char* text, char* name, size_t size, char* why, size_t why_max) {
    char want[FIELD_MAX];
    int r = user_param(text, want, sizeof want, why, why_max);
    if (r == USER_NOT_MEASURED) return -1;
    if (r == USER_OTHER_DIRECTORY) {
        (void)no(why, why_max, "a user of another directory than PACK-ONE");
        return -1;
    }
    if (r > 0) {
        (void)refuse((uint32_t)r);
        return r;
    }
    if (want[0] == '\0') {
        (void)no(why, why_max, "an empty user name");
        return -1;
    }
    r = mon_user_match(want, strlen(want), name, size, why, why_max);
    if (r > 0) (void)refuse((uint32_t)r);   /* TST: AMBIGUOUS USER NAME; NOSUCHU: NO SUCH USER NAME */
    return r;
}

/* The size in pages of the main directory, as the host gives it (MonDirectoryInfo.size_pages, as for
 * DIRECTORY-STATISTICS): 0, or -1 with why when the host gives no directory, no main one, or no size. */
static int main_dir_size(int64_t* size, char* why, size_t why_max) {
    MonDirectoryInfo d;
    const int n = mon_hf_dir_count();
    for (int i = 0; i < n; i++) {
        if (mon_hf_dir_entry(i, &d) != 0) break;
        if (!d.is_main) continue;
        if (d.size_pages == 0u || d.size_pages > MON_DIRECTORY_MAX_PAGES) {
            (void)no(why, why_max, "GIVE-USER-SPACE: no stored unreserved count and no usable size for the main directory");
            return -1;
        }
        *size = (int64_t)d.size_pages;
        return 0;
    }
    (void)no(why, why_max, "GIVE-USER-SPACE: no stored unreserved count and the host names no main directory");
    return -1;
}

static int run_give_user_space(const Fields* f, const char* text, char* why, size_t why_max) {
    char name[FIELD_MAX];
    long n = 0;
    int64_t unreserved;
    int r;
    (void)text;
    if (strcmp(mon_session()->user, "SYSTEM") != 0) return refuse(MON_ERR_NOT_AUTHORIZED);
    r = named_user(field(f, 0), name, sizeof name, why, why_max);
    if (r < 0) return MON_COMMAND_NOT_SUPPORTED;
    if (r > 0) return MON_COMMAND_DONE;
    /* an empty answer is 0 (TWO PAGES MUST BE LEFT UNRESERVED with 0 free) */
    if (field(f, 1)[0] && !decimal(field(f, 1), &n)) return refuse(MON_ERR_NOT_DECIMAL);
    if (n < 0) return refuse(MON_ERR_ILLEGAL_PARAMETER);
    /* The stored count when USERS.JSON has one; else the count DIRECTORY-STATISTICS works out for the main
     * directory (dir_counts; the owner's decision: the disc numbers are emulated per root, a new user gets as much
     * as fits). Lane 2 (lane B, ue-installer-commands-lane2-2026-12-21.md section 5.44): 100 given took exactly 100
     * from DIRECTORY-STATISTICS' unreserved pages. */
    if (!mon_config_get_unreserved_pages(&unreserved)) {
        int64_t unused = 0;
        char cwhy[200];
        if (main_dir_size(&unreserved, why, why_max) != 0) return MON_COMMAND_NOT_SUPPORTED;
        if (dir_counts(unreserved, &unreserved, &unused, cwhy, sizeof cwhy) != 0)
            return no(why, why_max, cwhy);
    }
    /* free 0: 100 NOT SO MUCH, 0 TWO PAGES; free 2: 3 NOT SO MUCH, 2 TWO PAGES */
    if (n > unreserved) return refuse(054);
    if (unreserved - n < 2) return refuse(0160);
    if (mon_config_move_user_space(name, n, why, why_max) != 0) return MON_COMMAND_NOT_SUPPORTED;
    return MON_COMMAND_DONE;   /* the number is added to the user's reserve */
}

/* GIVE-USER-SPACE through 70B from an ND-100 program (the UE installer's GIVE_USER_SPACE, "<dir>:<user> <n>").
 * nd-lang probes GUSA, GUSB, GUSC on lane 2 as SYSTEM (lane2-commands/GUS.cmds, round 42 of
 * docs/measurements/test-system-layout-2026-12-13.md), each back at P+1 with A D T X as loaded:
 * PACK-ONE:QQGU 5 gave 5 pages and printed nothing; QQGU 999999 printed CR LF, NOT SO MUCH SPACE UNRESERVED IN
 * DIRECTORY, CR LF; QQGU,-1 printed ILLEGAL PARAMETER the same way. So the pages are given and the errors printed
 * as at the @ prompt (run_give_user_space). The carve: the command table row of GIVE-USER-SPACE points at GIUSE
 * (006-S3FS 144612B) for both doors. Not measured from a program, so stopped by name: a user other than SYSTEM,
 * and no page count (the @ prompt asks NUMBER OF PAGES:). */
static int give_user_space_from_program(const char *params, char *why, size_t why_max)
{
    Fields f;
    memset(&f, 0, sizeof f);
    if (strcmp(mon_session()->user, "SYSTEM") != 0)
        return no(why, why_max,
                  "GIVE-USER-SPACE through 70B by a user other than SYSTEM: not measured");
    if (cut(params ? params : "", &f) != 0 || f.n < 2 || field(&f, 1)[0] == '\0')
        return no(why, why_max,
                  "GIVE-USER-SPACE through 70B without a page count (its question): not measured");
    return run_give_user_space(&f, NULL, why, why_max);
}

/* GIVE-OBJECT-BLOCKS <user>,<blocks>: lane 2 as SYSTEM (nd-lang docs/measurements/user-file-limit-2026-12-18.md):
 * GIVE-OBJECT-BLOCKS SYSTEM,1 printed nothing, USER-STATISTICS then gave MAXIMUM NUMBER OF FILES : 512 and the next
 * file took object index 400B. The manual (ND-60.128.5 p. 152): 1-15 more blocks, decimal, 16 at most, SYSTEM only
 * on a hard disk. Not measured, so stops by name: its questions, a user other than SYSTEM giving, a directory name,
 * an abbreviated or unknown user name, a count outside 1-15 or past 16 blocks. */
static int run_give_object_blocks(const Fields* f, const char* text, char* why, size_t why_max) {
    long n = 0;
    unsigned have = 0;
    (void)text;
    if (strcmp(mon_session()->user, "SYSTEM") != 0) return no(why, why_max, "GIVE-OBJECT-BLOCKS by a user other than SYSTEM");
    if (f->n < 2 || !field(f, 0)[0] || !field(f, 1)[0])
        return no(why, why_max, "GIVE-OBJECT-BLOCKS without both parameters (its questions)");
    if (strchr(field(f, 0), ':')) return no(why, why_max, "GIVE-OBJECT-BLOCKS with a directory name");
    if (!mon_config_get_user_index(field(f, 0), NULL, NULL))
        return no(why, why_max, "GIVE-OBJECT-BLOCKS of a name that is not a user's whole name");
    if (!decimal(field(f, 1), &n) || n < 1 || n > 15)
        return no(why, why_max, "GIVE-OBJECT-BLOCKS of a count that is not 1 to 15");
    if (!mon_config_get_object_blocks(field(f, 0), &have))
        return no(why, why_max, "GIVE-OBJECT-BLOCKS: the user's " MON_CONFIG_OBJECT_BLOCKS_KEY " is not 1 to 16");
    if (have + (unsigned)n > MON_CONFIG_OBJECT_BLOCKS_MAX) return no(why, why_max, "GIVE-OBJECT-BLOCKS past 16 object blocks");
    if (mon_config_give_object_blocks(field(f, 0), (unsigned)n, why, why_max) != 0) return MON_COMMAND_NOT_SUPPORTED;
    return MON_COMMAND_DONE;
}

/* Measured once: TAKE-USER-SPACE LANE2,100 as SYSTEM gave the pages back to the directory and
 * printed nothing. Every other form stops by name. */
static int run_take_user_space(const Fields* f, const char* text, char* why, size_t why_max) {
    char name[FIELD_MAX];
    long n = 0;
    int64_t reserved;
    int r;
    (void)text;
    if (strcmp(mon_session()->user, "SYSTEM") != 0) return no(why, why_max, "TAKE-USER-SPACE by a user other than SYSTEM");
    if (f->n < 2 || !field(f, 1)[0]) return no(why, why_max, "TAKE-USER-SPACE without both parameters (its questions)");
    r = named_user(field(f, 0), name, sizeof name, why, why_max);
    if (r < 0) return MON_COMMAND_NOT_SUPPORTED;
    if (r > 0) return MON_COMMAND_DONE;
    if (!decimal(field(f, 1), &n) || n < 0) return no(why, why_max, "TAKE-USER-SPACE of a page count that is not 0 or more");
    if (!mon_config_get_pages_reserved(name, &reserved) || n > reserved)
        return no(why, why_max, "TAKE-USER-SPACE of more pages than the user has reserved");
    if (mon_config_move_user_space(name, -(int64_t)n, why, why_max) != 0) return MON_COMMAND_NOT_SUPPORTED;
    return MON_COMMAND_DONE;
}

static int run_delete_user(const Fields* f, const char* text, char* why, size_t why_max) {
    char name[FIELD_MAX], path[1024];
    int r;
    (void)text;
    if (strcmp(mon_session()->user, "SYSTEM") != 0) return refuse(MON_ERR_NOT_AUTHORIZED);
    r = named_user(field(f, 0), name, sizeof name, why, why_max);   /* "123,X": X passed over */
    if (r < 0) return MON_COMMAND_NOT_SUPPORTED;
    if (r > 0) return MON_COMMAND_DONE;
    snprintf(path, sizeof path, "%s/%s", mon_system()->sintran_root, name);
    r = mon_directory_has_entries(path);
    if (r < 0) return no(why, why_max, "DELETE-USER: the host folder of the user cannot be read");
    if (r > 0) return refuse(052);   /* TSTF with one file, SYSTEM: USER HAS FILES */
    for (const MonSession* o = mon_system()->sessions; o; o = o->next) {
        if (o->logged_in && strcasecmp(o->user, name) == 0)
            return no(why, why_max, "DELETE-USER of a user who is logged in (not measured)");
    }
    if (mon_config_delete_user(name, why, why_max) != 0) return MON_COMMAND_NOT_SUPPORTED;
    return MON_COMMAND_DONE;   /* no question, nothing printed; the slot is free again */
}

/* ---- CREATE-FRIEND, DELETE-FRIEND, SET-FRIEND-ACCESS, LIST-FRIENDS, SET-INITIAL-FRIEND-ACCESS ----
 * S3FS commands (3COMT word 1 177777B; bodies CRFRI 146763B, DLFRI 147160B, SFRIA 147311B, LIST-FRIENDS 147516B,
 * SET-INITIAL-FRIEND-ACCESS 147457B in 006-S3FS). Every text, question and order below was printed by SINTRAN III
 * VSX/500 L on lane 2 as LANE2, RONNY, FRX and SYSTEM (nd-lang docs/measurements/friends-2026-12-09.md, command files
 * FRA1 and FRA2). The friends are the user entry's eight slots (mon_config_read_friend_slots). */

/* The access letters of SET-FRIEND-ACCESS and SET-INITIAL-FRIEND-ACCESS: R W A C D in any order and case
 * (DCA, rwa); an empty answer, N and NR give none; another character 021B and nothing changes (X, RWAX). This is
 * not 237B's reading, where NR gave own READ (mon_rights_letters). 0 and the bits; 021B; -1 with why for a form
 * with N that was not measured (RN, NW, ...). */
static int friend_access(const char* text, unsigned* bits, char* why, size_t why_max) {
    static const char order[] = "RWACD";
    unsigned b = 0;
    if (strcasecmp(text, "N") == 0 || strcasecmp(text, "NR") == 0) {
        *bits = 0;
        return 0;
    }
    for (const char* p = text; *p; p++) {
        const char* at = strchr(order, toupper((unsigned char)*p));
        if (*p == 'N' || *p == 'n') {
            (void)no(why, why_max, "access letters with N other than N and NR (not measured)");
            return -1;
        }
        if (!at) return MON_ERR_ILLEGAL_CHARACTER;
        b |= 1u << (unsigned)(at - order);
    }
    *bits = b;
    return 0;
}

/* SET-DEFAULT-FILE-ACCESS <public>,<friend>,<own> (SDFIA, 006-S3FS 157247B): the current user's default access
 * word, own bits 0-4, friend 5-9, public 10-14. The UE installer gives ",N,RWAD,," and ",,RWACD,," in a MODE job.
 * Lane 2 (nd-lang lane2-commands/SDF.cmds and probe SDFA, round 42 of docs/measurements/test-system-layout-
 * 2026-12-13.md; lane B, ue-installer-commands-lane2-2026-12-21.md sections 5.4 and 5.5): an empty field leaves
 * its tier as it was; N none; a fourth field is not looked at (N,N,RWACD,UTILITY left UTILITY as it was and set
 * the current user); a bad letter (X, NOSUCHU) CR LF ILLEGAL CHARACTER IN PARAMETER CR LF; nothing printed
 * otherwise; through 70B the same, P+1. The word lasted over a log-out and a cold boot, so it is kept with the
 * user in USERS.JSON. The carve: SDFIA reads all three fields (CLPAR) before it writes, and any failure leaves
 * through the exit, so a bad field changes nothing. Not measured, so stopped by name: no parameters (it asks
 * PUBLIC ACCESS (R,W,A,C,D IN COMBINATIONS OR N):), more than four fields, N with other letters. */
static int set_default_access(const Fields *f, char *why, size_t why_max)
{
    const char *user = mon_session()->user;
    unsigned word = 0, bits[3];
    if (f->n < 1)
        return no(why, why_max, "SET-DEFAULT-FILE-ACCESS without parameters (its questions)");
    if (f->n > 4)
        return no(why, why_max, "SET-DEFAULT-FILE-ACCESS with more than four fields");
    int r = mon_config_get_default_file_access(user, &word);
    if (r < 0)
        return no(why, why_max,
                  "SET-DEFAULT-FILE-ACCESS: the user's " MON_CONFIG_DEFAULT_ACCESS_KEY
                  " is of a wrong form");
    if (r == 0)
        word = MON_RIGHTS_SYSTEM_DEFAULT;
    for (unsigned i = 0; i < 3u; i++)
    {
        bits[i] = 0177777u; /* left as it was */
        if ((int)i >= f->n || field(f, i)[0] == 0)
            continue;
        /* a letter other than R W A C D N: ILLEGAL CHARACTER IN PARAMETER (lane 2: X, NOSUCHU) */
        if (field(f, i)[strspn(field(f, i), "RWACDNrwacdn")] != '\0')
            return refuse(MON_ERR_ILLEGAL_CHARACTER);
        r = friend_access(field(f, i), &bits[i], why, why_max);
        if (r < 0)
            return MON_COMMAND_NOT_SUPPORTED;
        if (r > 0)
            return refuse((uint32_t)r);
    }
    static const unsigned shift[3] = {10u, 5u, 0u}; /* public, friend, own */
    for (unsigned i = 0; i < 3u; i++)
    {
        if (bits[i] == 0177777u)
            continue;
        word = (word & ~(037u << shift[i])) | (bits[i] << shift[i]);
    }
    if (mon_config_set_default_file_access(user, word & 077777u, why, why_max) != 0)
        return MON_COMMAND_NOT_SUPPORTED;
    return MON_COMMAND_DONE;
}

static int run_set_default_file_access(const Fields *f, const char *text, char *why, size_t why_max)
{
    (void)text;
    return set_default_access(f, why, why_max);
}

static int set_default_access_from_program(const char *params, char *why, size_t why_max)
{
    Fields f;
    const char *p = params ? params : "";
    while (*p == ' ')
        p++;
    if (*p == ',')
        p++; /* the comma that ends the command word (SDFA: ",R,RW,,") */
    memset(&f, 0, sizeof f);
    if (cut(p, &f) != 0)
        return no(why, why_max, "SET-DEFAULT-FILE-ACCESS through 70B: a line not cut");
    return set_default_access(&f, why, why_max);
}

/* The words LIST-FRIENDS prints for the bits: READ, WRITE, APPEND, COMMON, DIRECTORY, or NONE. */
static void friend_access_words(unsigned bits, char* out, size_t size) {
    static const char* const words[] = {"READ", "WRITE", "APPEND", "COMMON", "DIRECTORY"};
    size_t n = 0;
    out[0] = '\0';
    for (unsigned i = 0; i < 5u; i++) {
        if (!(bits & (1u << i))) continue;
        n += (size_t)snprintf(out + n, size - n, "%s%s", n ? ", " : "", words[i]);
    }
    if (n == 0u) snprintf(out, size, "NONE");
}

/* The time and date USER-STATISTICS prints for a packed ND date word: "13.09.05  JULY 6, 1998". */
static void ust_date(uint32_t word, char *out, size_t size)
{
    static const char *const months[12] = {"JANUARY",   "FEBRUARY", "MARCH",    "APRIL",
                                           "MAY",       "JUNE",     "JULY",     "AUGUST",
                                           "SEPTEMBER", "OCTOBER",  "NOVEMBER", "DECEMBER"};
    MonNdDate d;
    mon_nd_date_unpack(word, &d);
    const char *m = (d.month >= 1 && d.month <= 12) ? months[d.month - 1] : "?";
    (void)snprintf(out, size, "%02d.%02d.%02d  %s %d, %d", d.hour, d.minute, d.second, m, d.day,
                   d.year);
}

static uint32_t ust_u32(const uint8_t *e, size_t at)
{
    return ((uint32_t)e[at] << 24) | ((uint32_t)e[at + 1u] << 16) | ((uint32_t)e[at + 2u] << 8) |
           e[at + 3u];
}

/* One user's block as USER-STATISTICS printed it on lane 2 (UST1): "USER n : DIR:NAME", then lines indented 14:
 * CREATED, LAST DATE ENTERED (left out when the date is 0: FLOPPY-USER, never entered), the three default
 * accesses (public bits 14-10, friend 9-5, own 4-0 of the access word, the LIST-FRIENDS words), "n PAGES USED OUT
 * OF n PAGES" (used, reserved) and MAXIMUM NUMBER OF FILES (256 a object block, OBL1). Appended to text; 0, or -1
 * with why when an entry value is not known (no number is made up). */
static int ust_block(const char *user, const char *dir, char *text, size_t cap, size_t *len,
                     char *why, size_t why_max)
{
    uint8_t e[64];
    unsigned blocks = 0;
    char created[48], entered[48], pub[64], fri[64], own[64], last[96] = "";
    if (mon_config_user_entry(user, e, why, why_max) != 0)
        return -1;
    if (mon_config_get_object_blocks(user, &blocks) != 1)
    {
        (void)snprintf(why, why_max, "USER-STATISTICS: the object blocks of user %s are not known",
                       user);
        return -1;
    }
    const unsigned access = ((unsigned)e[40] << 8) | e[41];
    ust_date(ust_u32(e, 20), created, sizeof created);
    if (ust_u32(e, 24) != 0u)
    {
        ust_date(ust_u32(e, 24), entered, sizeof entered);
        (void)snprintf(last, sizeof last, "              LAST DATE ENTERED %.47s\r\n", entered);
    }
    friend_access_words((access >> 10) & 037u, pub, sizeof pub);
    friend_access_words((access >> 5) & 037u, fri, sizeof fri);
    friend_access_words(access & 037u, own, sizeof own);
    const int w = snprintf(text + *len, cap - *len,
                           "USER %u : %s:%s\r\n"
                           "              CREATED %s\r\n"
                           "%s"
                           "              DEFAULT PUBLIC ACCESS : %s\r\n"
                           "              DEFAULT FRIEND ACCESS : %s\r\n"
                           "              DEFAULT OWN ACCESS : %s\r\n"
                           "              %lu PAGES USED OUT OF %lu PAGES\r\n"
                           "              MAXIMUM NUMBER OF FILES : %u\r\n",
                           (unsigned)e[37], dir, user, created, last, pub, fri, own,
                           (unsigned long)ust_u32(e, 32), (unsigned long)ust_u32(e, 28),
                           blocks * MON_CONFIG_OBJECT_BLOCK_FILES);
    if (w < 0 || (size_t)w >= cap - *len)
    {
        (void)snprintf(why, why_max, "%s", "USER-STATISTICS: a listing this long");
        return -1;
    }
    *len += (size_t)w;
    return 0;
}

/* USER-STATISTICS through 70B from an ND-100 program (the UE installer's USER-STATISTICS,<<P1>>:<P0>,<TEMPFILE>,
 * XMSG-IN-L03's USER-STATISTICS,<P0>,<TEMPFILE>). Measured on lane 2 (nd-lang tools/image/lane2-commands/UST1.cmds,
 * 2026-12-21): the parameters are a user name, as DIR:NAME, :NAME or NAME, and the output unit; one comma or blanks
 * after the command name. A start of a name is the user (SYS was SYSTEM); an empty name lists every user in
 * user-index order; a name no user has prints nothing. No CR LF before the first block. To TERMINAL the blocks;
 * to a file nothing on the terminal and the blocks in the file with even parity (399 bytes for SYSTEM, the same as
 * the terminal's); a file not there: NO SUCH FILE NAME. The L07 routine is 145376B in 006-S3FS (a loop over the
 * user entries, not carved further). Stops by name: no parameters (lane 2 asked USER NAME:, the rest not
 * measured), another directory name, the start of more than one name, a user whose entry values are not known. */
static int user_statistics_from_program(const char *params, char *why, size_t why_max)
{
    char want[FIELD_MAX], out[FIELD_MAX], name[64], dirname[64];
    static char text[8192];
    size_t len = 0;
    text[0] = '\0';
    Fields f;
    MonDirectoryInfo d;
    const char *p = params ? params : "";
    memset(&f, 0, sizeof f);
    while (*p == ' ')
        p++;
    if (*p == ',')
        p++;
    if (*p == '\0')
        return no(why, why_max,
                  "USER-STATISTICS through 70B with no parameters (the questions not measured)");
    if (cut(p, &f) != 0)
        return no(why, why_max,
                  "USER-STATISTICS through 70B with other than a user name and an output unit: not "
                  "measured");
    /* The name and three empty fields, the UE installer UE-INSTALL-C01's "USER-STATISTICS
     * PACK-ONE:USER-ENVIRONMENT,,," (lane B run queinst1b, 2026-12-23): the block on the terminal at once, as to
     * TERMINAL. The same shape as LIST-FILES' "NAME,," (list_files_from_program). One or two empty fields were
     * not measured and stop below. */
    if (f.n == 4 && f.f[1][0] == '\0' && f.f[2][0] == '\0' && f.f[3][0] == '\0')
    {
        f.n = 2;
        (void)snprintf(f.f[1], sizeof f.f[1], "%s", "TERMINAL");
    }
    if (f.n != 2 || f.f[1][0] == '\0')
        return no(why, why_max,
                  "USER-STATISTICS through 70B with other than a user name and an output unit: not "
                  "measured");
    upper(field(&f, 0), want, sizeof want);
    upper(field(&f, 1), out, sizeof out);
    /* The directories (nd-lang UST2.cmds and UST3.cmds, lane 2 with the UE floppy entered as a second directory): a
     * bare name, :NAME and an empty name read the default directories (the main one first; the floppy's users came
     * after PACK-ONE's once it was made a default directory); DIR:NAME reads the directory DIR names, short names
     * as GDIRI takes them (2105:FLOPPY-USER was the floppy's); a directory name no directory has printed nothing.
     * Only the main directory's user entries are kept here (USERS.JSON), so the users of any other directory stop
     * by name. */
    const int ndirs = mon_hf_dir_count();
    if (ndirs < 1)
        return no(why, why_max, "USER-STATISTICS: the host cannot list the directories");
    bool have_main = false;
    bool other_default = false;
    for (int i = 0; i < ndirs; i++)
    {
        MonDirectoryInfo e;
        if (mon_hf_dir_entry(i, &e) != 0)
            return no(why, why_max, "USER-STATISTICS: a directory entry not read");
        if (e.is_main && !have_main)
        {
            d = e;
            have_main = true;
        }
        else if (e.is_default)
        {
            other_default = true;
        }
    }
    if (!have_main)
        return no(why, why_max, "USER-STATISTICS: no main directory is entered");
    const bool to_terminal = output_is_terminal(out);
    if (to_terminal && strcmp(out, "TERMINAL") != 0)
        return no(why, why_max,
                  "USER-STATISTICS through 70B to another name for the terminal: not measured");
    const char *colon = strchr(want, ':');
    const char *who = want;
    if (colon && colon != want)
    {
        char dirtext[FIELD_MAX];
        MonDirectoryInfo named;
        (void)snprintf(dirtext, sizeof dirtext, "%.*s", (int)(colon - want), want);
        const int fr = mon_directory_find(dirtext, &named);
        if (fr == 026)
        {
            if (!to_terminal)
                return no(why, why_max,
                          "USER-STATISTICS of a directory not entered to a file: not measured");
            return MON_COMMAND_DONE; /* NOSUCHDIR:SYSTEM printed nothing (UST2) */
        }
        if (fr != 0)
            return no(why, why_max,
                      "USER-STATISTICS with an ambiguous directory name, or the list not read: not "
                      "measured");
        if (named.index != d.index)
            return no(why, why_max,
                      "USER-STATISTICS of the users of a directory other than the main one: their "
                      "entries are not kept");
    }
    else if (other_default)
    {
        return no(why, why_max,
                  "USER-STATISTICS with no directory name while another directory is a default one "
                  "too: that directory's user entries are not kept");
    }
    if (colon)
        who = colon + 1;
    (void)snprintf(dirname, sizeof dirname, "%s", d.name);
    /* the users that fit, in user-index order (0 to 255), the normal block each, nothing between them: a name that
     * is the start of more than one user name lists them all (the NOTIS lane, lane 2 run ~/notis-lane/l2/nust1 on
     * wp1w-ds.img: NOTIS and NOT each gave USER 10 NOTIS then USER 11 NOTIS-DS; NOTIS-DS only its own; to a
     * temporary file the same text with even parity; the L07 carve USEST 145376B is one loop over the user
     * entries). A user whose values are not known stops by name before anything is printed or written. */
    const size_t wl = strlen(who);
    for (unsigned idx = 0; idx < 256u; idx++)
    {
        for (size_t i = 0; mon_config_get_user_at(i, name, sizeof name) == 1; i++)
        {
            unsigned di = 0, ui = 0;
            if (strncmp(name, who, wl) != 0)
                continue;
            if (mon_config_get_user_index(name, &di, &ui) != 1)
                return no(why, why_max, "USER-STATISTICS: a user's index is not known");
            if (ui != idx)
                continue;
            if (ust_block(name, dirname, text, sizeof text, &len, why, why_max) != 0)
                return MON_COMMAND_NOT_SUPPORTED;
        }
    }
    if (to_terminal)
    {
        mon_command_put_text(text);
        return MON_COMMAND_DONE;
    }
    if (out[0] != '"')
    {
        char path[512], ftext[200];
        if (mon_file_host_path(out, "SYMB", path, sizeof path, ftext, sizeof ftext) ==
                MON_ERR_NO_SUCH_FILE_NAME &&
            !mon_name_is_terminal(out))
            return refuse(MON_ERR_NO_SUCH_FILE_NAME);
    }
    MonCommandLines lines;
    memset(&lines, 0, sizeof lines);
    lines.buf = text;
    lines.n = len;
    lines.cap = sizeof text;
    const int r = output_write(out, &lines, why, why_max);
    if (r == 0)
        return MON_COMMAND_DONE;
    if (r > 0)
        return refuse((uint32_t)r);
    return MON_COMMAND_NOT_SUPPORTED;
}

/* USER-STATISTICS typed at @ (MON lane low boot 100, lane 2, SYSTEM on wp1w-ds.img, WSL
 * ~/mlow-keep/b100-lost-transcript.txt lines 58-79): "USER-STATISTICS NOTIS,TERMINAL" printed exactly the blocks the
 * 70B door prints (USER 10 NOTIS, then USER 11 NOTIS-DS), nothing before them, then the @ prompt. So the name and the
 * output unit go to the 70B body; any other shape (no parameters, one field, more) was not measured at @. */
static int run_user_statistics(const Fields* f, const char* text, char* why, size_t why_max) {
    char line[2 * FIELD_MAX + 4];
    (void)text;
    if (f->n != 2 || field(f, 1)[0] == '\0')
        return no(why, why_max, "USER-STATISTICS at @ with other than a user name and an output unit: not measured");
    /* the 70B body takes the comma that ends the command word first */
    (void)snprintf(line, sizeof line, ",%s,%s", field(f, 0), field(f, 1));
    return user_statistics_from_program(line, why, why_max);
}

/* The user a friend command names: 0 and the name as USERS.JSON spells it; > 0 the code of a refusal (TOO LONG
 * PARAMETER for 17 characters or more, AMBIGUOUS USER NAME, `no_user` when none fits); -1 with why for a form not
 * measured. A start of a name that fits one user is that user (TE was TEST), a name typed in full wins over a longer
 * one, small letters are capitals (rt). */
static int friend_user(const char* text, uint32_t no_user, char* name, size_t size, char* why, size_t why_max) {
    char at[64], fit[64] = "";
    const size_t len = strlen(text);
    unsigned fits = 0;
    /* SET-FRIEND-ACCESS (17 characters) and SET-INITIAL-FRIEND-ACCESS as a friend name: TOO LONG PARAMETER;
     * CREATE-FRIEND (13) was taken as a name */
    if (len >= 17u) return MON_ERR_TOO_LONG_PARAMETER;
    if (len == 0u) { (void)no(why, why_max, "an empty friend name (not measured)"); return -1; }
    /* 16 characters is a name like any other (MON lane low boot 343: CREATE-FRIEND, DELETE-FRIEND and its start
     * USER-ENV for USER-ENVIRONMENT, WSL ~/mlow-keep/b343-transcript.txt); 14 and 15 were not typed */
    if (len == 14u || len == 15u) { (void)no(why, why_max, "a friend name of 14 or 15 characters (not measured)"); return -1; }
    for (const char* q = text; *q; q++) {
        if (!isalnum((unsigned char)*q) && *q != '-')
            { (void)no(why, why_max, "a character other than A-Z, 0-9 and - in a friend name (not measured)"); return -1; }
    }
    for (size_t i = 0; mon_config_get_user_at(i, at, sizeof at); i++) {
        if (strlen(at) < len || strncasecmp(at, text, len) != 0) continue;
        snprintf(fit, sizeof fit, "%s", at);
        if (strlen(at) == len) {
            fits = 1;
            break;
        }
        fits++;
    }
    if (fits > 1u) return 045;   /* S, R: AMBIGUOUS USER NAME */
    if (fits == 0u) return (int)no_user;
    if (strlen(fit) >= size) { (void)no(why, why_max, "a user name this long"); return -1; }
    snprintf(name, size, "%s", fit);
    return 0;
}

/* The slot of a friend: 0 to 7, or -1. */
static int friend_slot(const MonFriendSlot* slots, const char* name) {
    for (int i = 0; i < (int)MON_FRIEND_SLOTS; i++) {
        if (slots[i].used && strcasecmp(slots[i].name, name) == 0) return i;
    }
    return -1;
}

static int run_create_friend(const Fields* f, const char* text, char* why, size_t why_max) {
    MonFriendSlot slots[MON_FRIEND_SLOTS];
    char name[sizeof ((MonFriendSlot*)0)->name];
    unsigned bits;
    int r, free_slot = -1;
    (void)text;
    /* NOSUCH: NO SUCH USER NAME IN MAIN DIRECTORY (047B); UTILITY,X: the X passed over */
    r = friend_user(field(f, 0), 047, name, sizeof name, why, why_max);
    if (r < 0) return MON_COMMAND_NOT_SUPPORTED;
    if (r) return refuse((uint32_t)r);
    /* CRFRI's order: the user (above), the own user (147025B, 066B), the slots in use (147046B, 063B), a free
     * slot (147066B; none: 065B). LANE2 by LANE2 and SYSTEM by SYSTEM: ATTEMPT TO CREATE YOURSELF AS FRIEND. */
    if (strcasecmp(name, mon_session()->user) == 0) return refuse(066);
    if (mon_config_read_friend_slots(mon_session()->user, slots, why, why_max) != 0) return MON_COMMAND_NOT_SUPPORTED;
    if (friend_slot(slots, name) >= 0) return refuse(063);   /* RONNY again, rt: FRIEND ALREADY EXISTS */
    for (int i = 0; i < (int)MON_FRIEND_SLOTS && free_slot < 0; i++) {
        if (!slots[i].used) free_slot = i;
    }
    if (free_slot < 0) return refuse(065);   /* a ninth: ATTEMPT TO CREATE TOO MANY FRIENDS */
    bits = mon_system()->initial_friend_access;   /* SET-INITIAL-FRIEND-ACCESS; READ after a start */
    /* the first free slot: after DELETE-FRIEND RONNY (slot 0), SYSTEM went to slot 0, then TEST to slot 1 */
    slots[free_slot].used = true;
    snprintf(slots[free_slot].name, sizeof slots[free_slot].name, "%s", name);
    slots[free_slot].bits = bits;
    if (mon_config_write_friend_slots(mon_session()->user, slots, why, why_max) != 0) return MON_COMMAND_NOT_SUPPORTED;
    return MON_COMMAND_DONE;   /* nothing printed */
}

static int run_delete_friend(const Fields* f, const char* text, char* why, size_t why_max) {
    MonFriendSlot slots[MON_FRIEND_SLOTS];
    char name[sizeof ((MonFriendSlot*)0)->name];
    int r, slot;
    (void)text;
    /* NOSUCH: NO SUCH USER NAME (046B), not CREATE-FRIEND's 047B; R: AMBIGUOUS USER NAME */
    r = friend_user(field(f, 0), 046, name, sizeof name, why, why_max);
    if (r < 0) return MON_COMMAND_NOT_SUPPORTED;
    if (r) return refuse((uint32_t)r);
    if (mon_config_read_friend_slots(mon_session()->user, slots, why, why_max) != 0) return MON_COMMAND_NOT_SUPPORTED;
    slot = friend_slot(slots, name);
    if (slot < 0) return refuse(064);   /* TEST a second time, SYSTEM: NO SUCH FRIEND */
    slots[slot].used = false;            /* DLFRI 147243B STZ: the slot stays free, the others keep theirs */
    if (mon_config_write_friend_slots(mon_session()->user, slots, why, why_max) != 0) return MON_COMMAND_NOT_SUPPORTED;
    return MON_COMMAND_DONE;
}

static int run_set_friend_access(const Fields* f, const char* text, char* why, size_t why_max) {
    MonFriendSlot slots[MON_FRIEND_SLOTS];
    char name[sizeof ((MonFriendSlot*)0)->name];
    unsigned bits;
    int r, slot;
    (void)text;
    /* SFRIA reads both parameters and makes the bits (147325B-147340B) before it looks the user up (147344B):
     * the letters are checked first */
    r = friend_access(field(f, 1), &bits, why, why_max);
    if (r < 0) return MON_COMMAND_NOT_SUPPORTED;
    if (r) return refuse((uint32_t)r);   /* TEST,X and TEST,RWAX: ILLEGAL CHARACTER IN PARAMETER, unchanged */
    r = friend_user(field(f, 0), 046, name, sizeof name, why, why_max);
    if (r < 0) return MON_COMMAND_NOT_SUPPORTED;
    if (r) return refuse((uint32_t)r);   /* NOSUCH,R: NO SUCH USER NAME; R,R: AMBIGUOUS USER NAME */
    if (mon_config_read_friend_slots(mon_session()->user, slots, why, why_max) != 0) return MON_COMMAND_NOT_SUPPORTED;
    slot = friend_slot(slots, name);
    if (slot < 0) return refuse(064);   /* SYSTEM,R: NO SUCH FRIEND */
    slots[slot].bits = bits;
    if (mon_config_write_friend_slots(mon_session()->user, slots, why, why_max) != 0) return MON_COMMAND_NOT_SUPPORTED;
    return MON_COMMAND_DONE;
}

/* CREATE-FRIEND and SET-FRIEND-ACCESS through 70B/317B from an ND-100 program (the NOTIS DS install, DS-XCOM, after a
 * 241B NewUser: "CREATE-FRIEND SYSTEM" and "SET-FRIEND-ACCESS SYSTEM RWACD"). The typed commands' routines; lane 2's
 * answers at @ (run nfr1, the NOTIS lane, nd-lang 98aedd34e) are theirs: YOURSELF AS FRIEND, NO SUCH FRIEND, NO SUCH
 * USER NAME (IN MAIN DIRECTORY), a new friend with READ. A parameter left out asks at the terminal: not built from a
 * program, stops by name. */
static int create_friend_from_program(const char* params, char* why, size_t why_max) {
    Fields f;
    memset(&f, 0, sizeof f);
    if (cut(params ? params : "", &f) != 0 || f.n != 1 || field(&f, 0)[0] == '\0')
        return no(why, why_max, "CREATE-FRIEND through 70B with other than one name: not measured");
    return run_create_friend(&f, params, why, why_max);
}

static int set_friend_access_from_program(const char* params, char* why, size_t why_max) {
    Fields f;
    memset(&f, 0, sizeof f);
    if (cut(params ? params : "", &f) != 0 || f.n != 2 || field(&f, 0)[0] == '\0' || field(&f, 1)[0] == '\0')
        return no(why, why_max, "SET-FRIEND-ACCESS through 70B with other than a name and an access: not measured");
    return run_set_friend_access(&f, params, why, why_max);
}

/* LIST-FRIENDS name,output: each friend in a used slot whose name starts with the first parameter (R: RONNY and RT;
 * r the same; NOSUCH and SYSTEM, no friends: nothing; empty: all) as an empty line, "FRIEND <slot> : <name>" and the
 * access on a line of its own after 14 spaces; no friend at all prints nothing. To a file the same text with even
 * parity (FRL:SYMB, read back off the pack). */
static int run_list_friends(const Fields* f, const char* text, char* why, size_t why_max) {
    MonFriendSlot slots[MON_FRIEND_SLOTS];
    char want[FIELD_MAX], line[160], words[64];
    const char* out = field(f, 1);
    int r;
    (void)text;
    if (strlen(field(f, 0)) >= 17u) return no(why, why_max, "LIST-FRIENDS with a name of 17 characters or more");
    for (const char* q = field(f, 0); *q; q++) {
        if (!isalnum((unsigned char)*q) && *q != '-')
            return no(why, why_max, "LIST-FRIENDS with a character other than A-Z, 0-9 and - in the name");
    }
    upper(field(f, 0), want, sizeof want);
    if (mon_config_read_friend_slots(mon_session()->user, slots, why, why_max) != 0) return MON_COMMAND_NOT_SUPPORTED;
    const bool to_file = out[0] && !output_is_terminal(out);   /* ,, and an empty answer: the terminal */
    MonCommandLines lines = {0};
    for (unsigned i = 0; i < MON_FRIEND_SLOTS; i++) {
        char name[sizeof ((MonFriendSlot*)0)->name];
        if (!slots[i].used) continue;
        upper(slots[i].name, name, sizeof name);
        if (want[0] && strncmp(name, want, strlen(want)) != 0) continue;
        friend_access_words(slots[i].bits, words, sizeof words);
        snprintf(line, sizeof line, "\r\nFRIEND %u : %s\r\n              ACCESS : %s\r\n", i, name, words);
        mon_command_put_line(to_file ? &lines : NULL, line);
    }
    if (to_file) {
        r = output_write(out, &lines, why, why_max);   /* ,FRL:SYMB before the file was there: NO SUCH FILE NAME */
        free(lines.buf);
        if (r < 0) return MON_COMMAND_NOT_SUPPORTED;
        if (r > 0) return refuse((uint32_t)r);
    }
    return MON_COMMAND_DONE;
}

/* Every user but SYSTEM: YOU ARE NOT AUTHORIZED TO DO THIS at once, with no question (LANE2 and FRX, the bare
 * command and with RW or R). */
static int system_before_ask(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)f; (void)text; (void)why; (void)why_max;
    if (strcmp(mon_session()->user, "SYSTEM") != 0) return refuse(MON_ERR_NOT_AUTHORIZED);
    return MON_COMMAND_ASK;
}

/* SYSTEM: the access the next CREATE-FRIEND of any user gives (RW, then RONNY READ, WRITE; N, then TEST NONE; an
 * empty answer, then SCRATCH NONE; rwa; NR; X refused). The manual's "default = no change" is not what it did. */
static int run_set_initial_friend_access(const Fields* f, const char* text, char* why, size_t why_max) {
    unsigned bits;
    int r;
    (void)text;
    r = friend_access(field(f, 0), &bits, why, why_max);
    if (r < 0) return MON_COMMAND_NOT_SUPPORTED;
    if (r) return refuse((uint32_t)r);
    /* in memory only: a new start of the lane-2 pack gave READ again (nd-lang
     * docs/measurements/per-user-settings-2026-12-09.md) */
    mon_system()->initial_friend_access = bits;
    return MON_COMMAND_DONE;
}

/* MODE input-file,output-file: a job of command lines (mon_mode.h), MODE 102555B of S3CP as carved in NDInsight
 * .../re/command-processor/MODE-BATCH/MODE-102555.md. The input file has the type MODE when none is given, and on
 * NO SUCH FILE NAME the type SYMB (102607B-102623B; M1 took M1:MODE); the output file as LIST-FILES takes it; a
 * third parameter is passed over. An empty parameter is the terminal at the terminal and the job's current file in
 * a job (102631B, 102660B); TERMINAL is the terminal. A file that does not open: empty line, the text, empty line,
 * nothing run; in a job the job is aborted after it (MMB, MP6: NO SUCH FILE NAME framed, then
 * " *** BATCH JOB ABORTED ***"). Section 3 of nd-lang docs/measurements/sintran-command-lines-2026-12-02.md and the
 * vectors Q1 to Q5 of the carve.
 *
 * In a job the input is switched before the output parameter is fetched (102640B before 102644B), so the question
 * OUTPUT FILE: reads its answer from the NEW file (vector Q1): mode_input below runs from the row's before_ask as
 * soon as the input is there. At the terminal both questions are asked first, as before the port: what the line
 * editor reads an answer from once RIFIL is switched there is not carved (BUGS). */
/* MODE's error exit B-40 (what it prints is not carved): at the terminal an empty line, the text, an empty line
 * (MODE NOSUCH,"OJ"); in a job the text, then JABOR, whose "$ *** BATCH JOB ABORTED ***$" gives the line end
 * (lane 2 MMB: "\r\nNO SUCH FILE NAME\r\n\r\n *** BATCH JOB ABORTED ***\r\n\r\n"). */
static int mode_error_exit(uint32_t code) {
    if (!mon_mode_running()) return refuse_framed(code);
    mon_print_error_text(code);
    mon_mode_abort();
    return MON_COMMAND_DONE;
}

static int mode_input_stage(const Fields* f, char* why, size_t why_max) {
    const char* in = field(f, 0);
    int in_file, r;
    if (mon_mode_enter() != 0) return MON_COMMAND_DONE;     /* MODE STACK OVERFLOW: the job is aborted */
    if (in[0] == '\0') {
        if (!mon_mode_running()) return no(why, why_max, "MODE with its lines from the terminal (MODE ,TERMINAL)");
        if (mon_mode_set_input(MON_MODE_EMPTY, why, why_max) != 0) return MON_COMMAND_NOT_SUPPORTED;
        return MON_COMMAND_ASK;
    }
    if (output_is_terminal(in)) return no(why, why_max, "MODE with its lines from the terminal (MODE TERMINAL)");
    in_file = mon_file_open(in, "MODE", ACCESS_SEQ_READ);
    if (in_file == -46) in_file = mon_file_open(in, "SYMB", ACCESS_SEQ_READ);   /* 102614B: on error 056 */
    if (in_file < FILE_NUMBER_MIN) {
        if (in_file == -46) r = MON_ERR_NO_SUCH_FILE_NAME;
        else if (in_file == MON_OPEN_NO_RIGHT_BASE - MON_ERR_NOT_READ_ACCESS) r = MON_ERR_NOT_READ_ACCESS;
        else return no(why, why_max, "a MODE input file whose open answers another error");
        return mode_error_exit((uint32_t)r);
    }
    if (mon_mode_set_input(in_file, why, why_max) != 0) {
        (void)mon_file_close(in_file);
        return MON_COMMAND_NOT_SUPPORTED;
    }
    return MON_COMMAND_ASK;
}

static int mode_input(const Fields* f, char* why, size_t why_max) {
    const int r = mode_input_stage(f, why, why_max);
    if (r == MON_COMMAND_NOT_SUPPORTED) mon_mode_undo();
    return r;
}

/* The MODE row's before_ask: in a job, the input stage as soon as the input parameter is there. */
static int mode_before_ask(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)text;
    if (!mon_mode_running() || f->n < 1 || mon_mode_input_switched()) return MON_COMMAND_ASK;
    return mode_input(f, why, why_max);
}

static int run_mode(const Fields* f, const char* text, char* why, size_t why_max) {
    const char* out = field(f, 1);
    int out_file = 0, r = 0;
    (void)text;
    if (!mon_mode_input_switched()) {                      /* at the terminal: the input stage now */
        r = mode_input(f, why, why_max);
        if (r != MON_COMMAND_ASK) return r;
    }
    if (f->n < 2 || out[0] == '\0') {
        mon_mode_set_output(MON_MODE_EMPTY);                /* 102645B: no name */
        return MON_COMMAND_MODE;
    }
    if (output_is_terminal(out)) {
        mon_mode_set_output(MON_MODE_TERMINAL);
        return MON_COMMAND_MODE;
    }
    r = output_open(out, &out_file, why, why_max);
    if (r != 0) {
        if (r < 0) {
            mon_mode_undo();
            return MON_COMMAND_NOT_SUPPORTED;
        }
        mon_mode_output_failed();                          /* 102705B: the new input is closed */
        return mode_error_exit((uint32_t)r);
    }
    mon_mode_set_output(out_file);
    return MON_COMMAND_MODE;
}

/* MODE through 70B from an ND-100 program (ADA-INST-DD-A00 gives "MODE (SYSTEM)X-COM-55:MODE,(SYSTEM)INSTALL-ADA:TEMP").
 * The same MODE 102555B: it plugs the two files into the program's record and sets B-103 (ITEM4-MODE.md section 2);
 * it reads no line of the job itself. Lane 2, SYSTEM on terminal 1, a background program (nd-lang probes MPDA and
 * MPDB, docs/measurements/lane-b-round11-2026-12-14.md section 1):
 *   - "MODE QMD1:MODE,QMO1:TEMP": nothing printed, back at P+1 with A D T X as loaded, the program went on (its
 *     next CREATE-FILE made the file). What it wrote on its file 1 from then on went into QMO1:TEMP, not to the
 *     terminal, and the file began with it (no empty line first). After the program's end the job's lines ran,
 *     their echo in QMO1:TEMP after the program's text: CR LF, "@CC QMD1 A" CR CR LF, CR LF,
 *     "@CREATE-FILE QMDX:TEMP,0" CR CR LF, ...; the terminal showed only the @ after the job.
 *   - "MODE QMD1:MODE,TERMINAL": the same, the program's text stayed on the terminal.
 * So the program's file 1 is the job's console from here on (RIFIL / ROFIL, RP-P2-MONCALLS.NPL 2611-2615), and the
 * host carries the job out once the program has ended (mon_mode.h). The output left out inside a job the program set
 * up is mode_from_program_in_job below (MPDB 03). Not measured, so stopped by name: a parameter left out with no job
 * set up, any other MODE from a program while a job runs, an input file that does not open and an output file that
 * does not open. */
static int mode_from_program_in_job(const Fields* f, char* why, size_t why_max);

static int mode_from_program(const char* params, char* why, size_t why_max) {
    Fields f;
    memset(&f, 0, sizeof f);
    /* "MODE,G317MD:MODE,," (317B, the line NC-A06 gives): the comma after the command name parts it from the
     * parameters, as a space does */
    const char *pp = params ? params : "";
    while (*pp == ' ')
        pp++;
    if (*pp == ',')
        pp++;
    int cut_rc = cut(pp, &f);
    if (cut_rc == 0 && f.n == 1 && field(&f, 0)[0] != '\0' && mon_mode_running())
        return mode_from_program_in_job(&f, why, why_max);
    /* Both fields after the input file empty: the output is the terminal. Measured through 317B from an ND-500
     * program (nd-lang probe G317M, lane 2): "MODE,G317MD:MODE,," printed nothing, the normal return, the program went
     * on and the job's lines ran on the terminal after its end. 70B was not measured with this form; it takes it as
     * 317B does because the two are one body (COMSB and UECOM, mon_317B_ExecuteCommand.c). */
    static const char terminal[] = "TERMINAL";
    if (cut_rc == 0 && f.n == 3 && field(&f, 0)[0] != '\0' && field(&f, 1)[0] == '\0' &&
        field(&f, 2)[0] == '\0')
    {
        memcpy(f.f[1], terminal, sizeof terminal);
        f.n = 2;
    }
    if (cut_rc != 0 || f.n != 2 || field(&f, 0)[0] == '\0' || field(&f, 1)[0] == '\0')
        return no(why, why_max, "MODE through 70B without both files on the line (not measured)");
    if (mon_mode_running()) return no(why, why_max, "MODE through 70B while a MODE job runs (not measured)");
    const char* in = field(&f, 0);
    const char* out = field(&f, 1);
    if (output_is_terminal(in)) return no(why, why_max, "MODE through 70B with its lines from the terminal (not measured)");
    int in_file = mon_file_open(in, "MODE", ACCESS_SEQ_READ);
    if (in_file == -46) in_file = mon_file_open(in, "SYMB", ACCESS_SEQ_READ);   /* 102614B: on error 056 */
    if (in_file < FILE_NUMBER_MIN)
        return no(why, why_max, "MODE through 70B with an input file that does not open (not measured)");
    if (mon_mode_enter() != 0) {
        (void)mon_file_close(in_file);
        return no(why, why_max, "MODE through 70B: no memory for the job");
    }
    if (mon_mode_set_input(in_file, why, why_max) != 0) {
        (void)mon_file_close(in_file);
        mon_mode_undo();
        return MON_COMMAND_NOT_SUPPORTED;
    }
    int out_file = MON_MODE_TERMINAL;
    if (!output_is_terminal(out)) {
        const int r = output_open(out, &out_file, why, why_max);
        if (r != 0) {
            mon_mode_undo();
            if (r < 0) return MON_COMMAND_NOT_SUPPORTED;
            return no(why, why_max, "MODE through 70B with an output file that does not open (not measured)");
        }
    }
    mon_mode_set_output_from_program(out_file);
    mon_file_table_set_console(mon_mode_console());   /* the program's file 1 is the job's from here */
    return MON_COMMAND_DONE;
}

/* MODE through 70B with only the input file, given while a job the program set up runs. Lane 2, SYSTEM (nd-lang probe
 * MPDB case 03, docs/measurements/lane-b-round11-2026-12-14.md section 1, bytes from the run's session.log): after
 * "MODE QMD1:MODE,TERMINAL" from the same program, "MODE QMD2:MODE" printed "OUTPUT FILE: @CC QMD2 A\r\r\n", then
 * "\r\nNO SUCH FILE NAME\r\n\r\n *** BATCH JOB ABORTED ***\r\n\r\n"; the program ended there (its next case never
 * ran) and neither job ran. That is MODE 102555B as carved: in a job the input is switched first (102640B), so
 * OUTPUT FILE: reads its answer from the NEW file (vector Q1); the answer names no file, MODE's error exit in a job
 * prints the text and JABOR aborts every level (mode_error_exit). Only that path was measured: an inner level, an
 * input file that does not open, an answer without @, and an answer that opens a file stop by name. */
static int mode_from_program_in_job(const Fields* f, char* why, size_t why_max) {
    const char* in = field(f, 0);
    if (mon_mode_depth() != 0)   /* b52 / 2: 0 while only the outermost job runs (mon_mode_enter pushes nothing) */
        return no(why, why_max, "MODE through 70B inside an inner MODE level (not measured)");
    if (output_is_terminal(in))
        return no(why, why_max, "MODE through 70B in a job with its lines from the terminal (not measured)");
    int in_file = mon_file_open(in, "MODE", ACCESS_SEQ_READ);
    if (in_file == -46) in_file = mon_file_open(in, "SYMB", ACCESS_SEQ_READ);   /* 102614B: on error 056 */
    if (in_file < FILE_NUMBER_MIN)
        return no(why, why_max, "MODE through 70B in a job with an input file that does not open (not measured)");
    if (mon_mode_enter() != 0) {   /* one level pushed: no MODE STACK OVERFLOW here; -1 is no memory */
        (void)mon_file_close(in_file);
        return no(why, why_max, "MODE through 70B in a job: no memory for the job level");
    }
    if (mon_mode_set_input(in_file, why, why_max) != 0) {
        (void)mon_file_close(in_file);
        mon_mode_undo();
        return MON_COMMAND_NOT_SUPPORTED;
    }
    char* answer = mon_mode_question("OUTPUT FILE: ");
    if (answer == NULL) {
        mon_mode_undo();
        return no(why, why_max, "MODE through 70B in a job: the new input has no line for OUTPUT FILE: (not measured)");
    }
    if (mon_mode_question_aborted()) {   /* ILLEGAL COMMAND and JABOR are already written */
        free(answer);
        return no(why, why_max, "MODE through 70B in a job: an answer without @ (not measured through 70B)");
    }
    /* The answer is a parameter as on a typed line: it ends at a space or comma ("CC QMD2 A" names CC; at the @ in a
     * job "@CC P3 END" answered NO SUCH FILE NAME the same way, MP3). */
    Fields a;
    memset(&a, 0, sizeof a);
    const int cut_answer = cut(answer, &a);
    free(answer);
    if (cut_answer != 0 || a.n < 1) {
        mon_mode_undo();
        return no(why, why_max, "MODE through 70B in a job: an OUTPUT FILE: answer that does not cut (not measured)");
    }
    const char* out = field(&a, 0);
    int out_file = MON_MODE_TERMINAL;
    const int r = (out[0] == '\0' || output_is_terminal(out)) ? 0 : output_open(out, &out_file, why, why_max);
    if (r <= 0) {
        if (r == 0 && out_file >= FILE_NUMBER_MIN) (void)mon_file_close(out_file);
        mon_mode_undo();
        if (r < 0) return MON_COMMAND_NOT_SUPPORTED;
        return no(why, why_max, "MODE through 70B in a job: an OUTPUT FILE: answer that opens (not measured)");
    }
    mon_mode_output_failed();   /* 102705B: the new input is closed */
    (void)mode_error_exit((uint32_t)r);
    return MON_COMMAND_END_PROGRAM;
}

static int run_help(const Fields* f, const char* text, char* why, size_t why_max) {
    char want[FIELD_MAX];
    const char* out = field(f, 1);
    (void)text;
    upper(field(f, 0), want, sizeof want);
    if (want[0] == '"') want[0] = '\0';      /* HELP "CRE" gave the whole list */
    const bool to_file = out[0] && !output_is_terminal(out);
    MonCommandLines lines = {0};
    MonCommandLines* const to = to_file ? &lines : NULL;
    /* every record of 3COMT in table order, the empty-name record 255 left out: STOP-SYSTEM, RESTART-SYSTEM and
     * COLD-START have two records each and were printed twice, one line after the other (lane 2) */
    for (size_t i = 0; i < S3CP_COMMAND_RECORDS; i++) {
        const S3cpCommandRecord* rec = &s3cp_command_table[i];
        if (rec->name[0] == '\0') continue;
        if (want[0] && !mon_command_fits(want, strlen(want), rec->name)) continue;
        mon_command_put_line(to, rec->cls == 1u ? "RT:       " : rec->cls == 2u ? "SYSTEM:   " : "          ");
        mon_command_put_line(to, rec->name);
        mon_command_put_line(to, "\r\n");
    }
    if (want[0] == '\0') mon_command_put_line(to, "          \r\n"); /* the end of the whole list */
    if (to_file) {                           /* the empty line after the list stays at the terminal */
        const int r = output_write(out, &lines, why, why_max);
        free(lines.buf);
        if (r < 0) return MON_COMMAND_NOT_SUPPORTED;
        if (r > 0) return refuse_framed((uint32_t)r);
    }
    mon_command_put_text("\r\n");
    return MON_COMMAND_DONE;
}


/* ---- LOAD-REENTRANT-SEGMENT, DUMP-PROGRAM-REENTRANT, LIST-REENTRANT ----
 * Measured on lane 2 as SYSTEM (nd-lang docs/measurements/reentrant-segments-2026-12-04.md, the
 * commands the NOTIS-DS-NO-D04 installer DS-INSTALL-D:XCOM writes into its DS-LOAD mode file):
 * LOAD-REENTRANT-SEGMENT (SYSTEM)DS-SEG1-D04 DS1D and DUMP-PROGRAM-REENTRANT NOTIS-DS
 * (SYSTEM)NOTIS-DS-NO-D04 DSD printed nothing. Not measured, so stopped by name: another user than
 * SYSTEM (the manual, ND-60.128.5: "Permitted only for user SYSTEM"; the message is not known), a
 * missing parameter, a file that is not there, a name a segment already has. */

/* The :PROG file a command names is there; 0, or -1 with why set. A file of another user with no R for the
 * logged-in user, SYSTEM too: CR LF "NOT READ ACCESS" CR LF CR LF and no segment (lane 2, nd-lang
 * docs/measurements/reentrant-other-user-define-lane2-2026-12-13.md, (UTILITY)CTPRIV:PROG with access N,N,RWACD);
 * 1 when that was printed. */
static int prog_there(const char* file, const char* cmd, char* why, size_t why_max) {
    char path[MON_ROOT_PATH_MAX + 128];
    char pwhy[300];
    const int r = mon_file_host_path_read(file, "PROG", path, sizeof path, pwhy, sizeof pwhy);
    if (r == MON_ERR_NOT_DIRECTORY_ACCESS) {
        mon_print_error_text(MON_ERR_NOT_READ_ACCESS);
        mon_command_put_text("\r\n");
        return 1;
    }
    const int n = mon_file_open(file, "PROG", ACCESS_SEQ_READ);
    /* An ambiguous or a missing :PROG at the @ prompt (lane 2, the NOTIS lane's run nwp9, as SYSTEM, nd-lang
     * docs/measurements/notis-lane-2026-12-23.md): DUMP-PROGRAM-REENTRANT and LOAD-REENTRANT-SEGMENT printed CR LF,
     * AMBIGUOUS FILE NAME, CR LF CR LF, then @. In a MODE job (lane 2, MON lane low, WSL ~/mlow-m210, as SYSTEM)
     * DUMP-PROGRAM-REENTRANT of an ambiguous name printed the same and the job went on with its next line; the other
     * cases in a MODE job were not measured and stop by name. NO SUCH FILE NAME was measured for
     * DUMP-PROGRAM-REENTRANT, and for LOAD-REENTRANT-SEGMENT at @ as SYSTEM (MON lane low boot 189, lane 2, base8:
     * (SYSTEM)NOSUCHQQ LRSD, and (SYSTEM)LRA LRSB for a name only a :BPUN has, both CR LF NO SUCH FILE NAME CR LF CR LF,
     * no segment made). In a MODE job that is not measured for LOAD-REENTRANT-SEGMENT and stops by name. */
    const bool dump = strcmp(cmd, "DUMP-PROGRAM-REENTRANT") == 0;
    const bool load = strcmp(cmd, "LOAD-REENTRANT-SEGMENT") == 0;
    if ((n == -MON_ERR_AMBIGUOUS_FILE_NAME || (n == -MON_ERR_NO_SUCH_FILE_NAME && (dump || load))) &&
        (!mon_mode_running() || (dump && n == -MON_ERR_AMBIGUOUS_FILE_NAME))) {
        mon_print_error_text((uint32_t)-n);
        mon_command_put_text("\r\n");
        return 1;
    }
    if (n < FILE_NUMBER_MIN) {
        if (why && why_max) snprintf(why, why_max, "%s of a file whose open answers %d (not measured)", cmd, n);
        return -1;
    }
    (void)mon_file_close(n);
    return 0;
}

/* seg_optional: DUMP-PROGRAM-REENTRANT with no segment name (lane 2, nd-lang lane2-commands/DP2.cmds, round 25 of
 * docs/measurements/test-system-layout-2026-12-13.md): DUMP-PROGRAM-REENTRANT TELNET-CLIEN-D
 * (SYSTEM)TELNET-CLIEN-D01:PROG, the line of TCP-IP-LO-D02:MODE, printed nothing and LIST-REENTRANT listed
 * TELNET-CLIEN-D 6310B 6310B on segment 132B; SVTWO from PMONSV the same, and the probe's 322B of its own segment
 * name found nothing (N 177777B), so the segment has no name, as DUMP-REENTRANT's (mon_segment_dump_binary).
 * LOAD-REENTRANT-SEGMENT with no segment name was not measured and still stops. */
static int segment_checks(const char* cmd, const char* file, const char* seg, bool seg_optional, char* why,
                          size_t why_max) {
    if (strcmp(mon_session()->user, "SYSTEM") != 0) {
        if (why && why_max) snprintf(why, why_max, "%s by another user than SYSTEM (not measured)", cmd);
        return -1;
    }
    if (file[0] == '\0' || (seg[0] == '\0' && !seg_optional)) {
        if (why && why_max) snprintf(why, why_max, "%s without its file or segment name (not measured)", cmd);
        return -1;
    }
    /* LOAD-REENTRANT-SEGMENT at @ as SYSTEM (MON lane low boot 189, lane 2, base8): (SYSTEM)LRP ABCDEFGHIJKLMNOPQ, a
     * name of 17 characters, gave CR LF ILLEGAL SEGMENT NAME CR LF CR LF and no segment. Other commands, and a MODE
     * job, not measured. */
    const bool load = strcmp(cmd, "LOAD-REENTRANT-SEGMENT") == 0 && !mon_mode_running();
    if (strlen(seg) > MON_SEGMENT_NAME_MAX) {
        if (load) {
            mon_print_error_text(MON_ERR_ILLEGAL_SEGMENT_NAME);
            mon_command_put_text("\r\n");
            return 1;
        }
        if (why && why_max) snprintf(why, why_max, "%s with a segment name longer than %d (not measured)", cmd,
                                     MON_SEGMENT_NAME_MAX);
        return -1;
    }
    const int taken = seg[0] != '\0' ? mon_segment_number(seg, strlen(seg)) : -1;
    if (taken == MON_SEGMENT_TABLE_NOT_READ) {
        if (why && why_max) snprintf(why, why_max, "%s: %s", cmd, mon_segments_problem());
        return -1;
    }
    /* The RT LOADER's own two lines (MON lane low boot 189, lane 2, base8, as SYSTEM at @): a second
     * LOAD-REENTRANT-SEGMENT (SYSTEM)LRP LRSC gave CR LF SEGMENT NAME ALREADY DEFINED CR LF CR LF ERROR DETECTED BY
     * RT-LOADER IN BUILDING SEGMENT CR LF, then @ with no empty line; the segment as before. Measured with a :PROG that
     * is there; which check comes first when the file is missing too is not measured. */
    if (taken >= 0 && load) {
        mon_command_put_text("\r\nSEGMENT NAME ALREADY DEFINED\r\n\r\nERROR DETECTED BY RT-LOADER IN BUILDING SEGMENT\r\n");
        return 1;
    }
    if (taken >= 0) {
        if (why && why_max) snprintf(why, why_max, "%s to segment name %s, which a segment has (not measured)",
                                     cmd, seg);
        return -1;
    }
    return prog_there(file, cmd, why, why_max);
}

static int run_load_reentrant(const Fields* f, const char* text, char* why, size_t why_max) {
    unsigned n;
    (void)text;
    if (f->n > 2) return no(why, why_max, "LOAD-REENTRANT-SEGMENT with more than two parameters");
    const int c = segment_checks("LOAD-REENTRANT-SEGMENT", field(f, 0), field(f, 1), false, why, why_max);
    if (c == 1) return MON_COMMAND_DONE;
    if (c != 0) return MON_COMMAND_NOT_SUPPORTED;
    if (mon_segment_load(field(f, 1), field(f, 0), &n, why, why_max) != 0) return MON_COMMAND_NOT_SUPPORTED;
    return MON_COMMAND_DONE;
}

/* A subsystem name already in the list: "NAME ALREADY USED ON REENTRANT SUBSYSTEM" CR LF, no empty line before it,
 * nothing made (lane 2, nd-lang docs/measurements/reentrant-other-user-define-lane2-2026-12-13.md: DUMP-PROGRAM-
 * REENTRANT CONNECT-TO ... CCU and DEFINE-REENTRANT-PROGRAM LIST-SYSTEMS 2 3 CCT a second time). Matched in full. */
static bool reentrant_name_used(const char* name) {
    for (size_t i = 0; mon_reentrant_at(i); i++) {
        if (strcmp(mon_reentrant_at(i)->name, name) == 0) {
            mon_command_put_text("NAME ALREADY USED ON REENTRANT SUBSYSTEM\r\n");
            return true;
        }
    }
    return false;
}

/* An octal number of digits 0-7 only; false for anything else (a B suffix, a sign: not measured). */
static bool octal_field(const char* s, unsigned* out) {
    unsigned v = 0;
    if (!s[0] || strlen(s) > 6u) return false;
    for (const char* p = s; *p; p++) {
        if (*p < '0' || *p > '7') return false;
        v = v * 8u + (unsigned)(*p - '0');
    }
    if (v > 0177777u) return false;
    *out = v;
    return true;
}

/* CLEAR-REENTRANT-SEGMENT segment, as SYSTEM (lane 2, nd-lang lane2-commands/CRS1.cmds; the manual, ND-60.128.5:
 * "release the space on the segment file occupied by that segment. The segment number will then be free again";
 * the S3CP body is CRESE, L07 carve 046610B, which calls MON 167B and 164B). A segment LOAD-REENTRANT-SEGMENT made
 * (M2C1, 132B): nothing printed, the number listed free by LIST-FREE-SEGMENTS again and the name gone (a second
 * CLEAR-REENTRANT-SEGMENT M2C1 gave ILLEGAL SEGMENT NAME); LIST-REENTRANT as before. A name no segment has (ZZNOSEG,
 * M2): CR LF ILLEGAL SEGMENT NAME CR LF CR LF. A number no segment has (3777, above the first free number): CR LF NO
 * SUCH REENTRANT SEGMENT CR LF. Stopped by name, not measured: another user than SYSTEM, no parameter or more than
 * one, a segment with a subsystem name on it, the number of a segment there, a number below the first free one
 * (SINTRAN III's own segments are not in the table), small letters, a segment the RT LOADER made. */
static int run_clear_reentrant_segment(const Fields *f, const char *text, char *why, size_t why_max)
{
    const char *seg = field(f, 0);
    unsigned number;
    (void)text;
    if (strcmp(mon_session()->user, "SYSTEM") != 0)
        return no(why, why_max,
                  "CLEAR-REENTRANT-SEGMENT by another user than SYSTEM (not measured)");
    if (!seg[0])
        return no(why, why_max, "CLEAR-REENTRANT-SEGMENT with no segment (not measured)");
    for (int i = 1; i < f->n; i++)
        if (field(f, i)[0])
            return no(why, why_max,
                      "CLEAR-REENTRANT-SEGMENT with a second parameter (not measured)");
    if (octal_field(seg, &number))
    {
        if (mon_segment_by_number(number) != NULL)
            return no(why, why_max,
                      "CLEAR-REENTRANT-SEGMENT of the number of a segment there (not measured)");
        if (number < mon_segment_first_free())
            return no(
                why, why_max,
                "CLEAR-REENTRANT-SEGMENT of a number below the first free segment (not measured)");
        mon_command_put_text("\r\nNO SUCH REENTRANT SEGMENT\r\n");
        return MON_COMMAND_DONE;
    }
    for (const char *p = seg; *p; p++)
        if (*p >= 'a' && *p <= 'z')
            return no(why, why_max,
                      "CLEAR-REENTRANT-SEGMENT of a name in small letters (not measured)");
    if (mon_rt_segment_named(seg))
        return no(why, why_max,
                  "CLEAR-REENTRANT-SEGMENT of a segment the RT LOADER made (not measured)");
    const int n = mon_segment_number(seg, strlen(seg));
    if (n == MON_SEGMENT_TABLE_NOT_READ) return no(why, why_max, mon_segments_problem());
    if (n < 0)
        return refuse_framed(MON_ERR_ILLEGAL_SEGMENT_NAME);
    for (size_t i = 0; mon_reentrant_at(i); i++)
        if (mon_reentrant_at(i)->segment == (unsigned)n)
            return no(
                why, why_max,
                "CLEAR-REENTRANT-SEGMENT of a segment with a subsystem name on it (not measured)");
    if (mon_segment_clear((unsigned)n, why, why_max) != 0)
        return MON_COMMAND_NOT_SUPPORTED;
    if (mon_segment_delete_name((unsigned)n, why, why_max) != 0)
        return MON_COMMAND_NOT_SUPPORTED;
    return MON_COMMAND_DONE;
}

/* DEFINE-REENTRANT-PROGRAM name start restart segment, as SYSTEM (lane 2, nd-lang
 * docs/measurements/reentrant-other-user-define-lane2-2026-12-13.md, runs S99A and S99B; the line of the COSMOS load
 * mode files COS-HENT-E04, DEFINE-REENTRANT-PROGRAM LIST-SYSTEMS 2 3 CCT): nothing printed, the name listed with the
 * start and restart typed (octal) on the segment's number; blanks or commas between the parameters. A name in the list:
 * NAME ALREADY USED ON REENTRANT SUBSYSTEM. A segment name no reentrant segment has (NOSUCHS, and CTP, which a refused
 * DUMP-PROGRAM-REENTRANT did not make): CR LF ILLEGAL SEGMENT NAME (336B) CR LF CR LF. Stopped by name, not measured:
 * another user than SYSTEM, a missing parameter (lane 2 asked START ADDRESS (OCT): after the name alone; the other
 * questions were not read), a number that is not plain octal digits, more than four parameters, a segment the RT
 * LOADER made. */
static int run_define_reentrant_program(const Fields* f, const char* text, char* why, size_t why_max) {
    unsigned start, restart;
    (void)text;
    if (strcmp(mon_session()->user, "SYSTEM") != 0)
        return no(why, why_max, "DEFINE-REENTRANT-PROGRAM by another user than SYSTEM (not measured)");
    if (f->n > 4) return no(why, why_max, "DEFINE-REENTRANT-PROGRAM with more than four parameters (not measured)");
    if (f->n < 4 || !field(f, 0)[0] || !field(f, 1)[0] || !field(f, 2)[0] || !field(f, 3)[0])
        /* SINTRAN asked START ADDRESS (OCT): after the name alone (S99A); the other questions were not read */
        return no(why, why_max, "DEFINE-REENTRANT-PROGRAM with a parameter missing (not measured)");
    if (reentrant_name_used(field(f, 0))) return MON_COMMAND_DONE;
    if (!octal_field(field(f, 1), &start) || !octal_field(field(f, 2), &restart))
        return no(why, why_max, "DEFINE-REENTRANT-PROGRAM with a start or restart that is not plain octal digits "
                                "(not measured)");
    const char* seg = field(f, 3);
    const int number = mon_segment_number(seg, strlen(seg));
    if (number == MON_SEGMENT_TABLE_NOT_READ) return no(why, why_max, mon_segments_problem());
    if (number < 0) return refuse_framed(MON_ERR_ILLEGAL_SEGMENT_NAME);
    if (mon_reentrant_define(field(f, 0), start, restart, (unsigned)number, why, why_max) != 0)
        return MON_COMMAND_NOT_SUPPORTED;
    return MON_COMMAND_DONE;
}

/* A subsystem name longer than 17 characters: CR LF "TOO LONG SUBSYSTEM NAME" CR LF CR LF, nothing made (lane 2,
 * DUMP-PROGRAM-REENTRANT NOTIS-CALC-SW-D03X ..., nd-lang docs/measurements/notis-load-lines-lane2-2026-12-13.md, run
 * NTS; 17 characters were taken). Measured with the other parameters right; which check SINTRAN makes first was not. */
static bool subsystem_name_too_long(const char* name) {
    if (strlen(name) <= MON_REENTRANT_NAME_MAX) return false;
    mon_command_put_text("\r\nTOO LONG SUBSYSTEM NAME\r\n\r\n");
    return true;
}

static int run_dump_program_reentrant(const Fields* f, const char* text, char* why, size_t why_max) {
    unsigned n;
    (void)text;
    if (f->n > 3) return no(why, why_max, "DUMP-PROGRAM-REENTRANT with more than three parameters");
    if (field(f, 0)[0] == '\0') return no(why, why_max, "DUMP-PROGRAM-REENTRANT without a subsystem name");
    if (subsystem_name_too_long(field(f, 0))) return MON_COMMAND_DONE;
    if (reentrant_name_used(field(f, 0))) return MON_COMMAND_DONE;
    const int c = segment_checks("DUMP-PROGRAM-REENTRANT", field(f, 1), field(f, 2), true, why, why_max);
    if (c == 1) return MON_COMMAND_DONE;
    if (c != 0) return MON_COMMAND_NOT_SUPPORTED;
    if (mon_segment_dump_program(field(f, 0), field(f, 2), field(f, 1), &n, why, why_max) != 0)
        return MON_COMMAND_NOT_SUPPORTED;
    return MON_COMMAND_DONE;
}

/* A start or restart of DUMP-REENTRANT: plain octal digits, or -1 kept as 177777B (lane 2 DR3 and the NOTIS load mode
 * file WP-DUMP-K, "-1,-1"). Other forms were not measured: false. */
static bool start_field(const char* s, unsigned* out) {
    if (strcmp(s, "-1") == 0) {
        *out = 0177777u;
        return true;
    }
    return octal_field(s, out);
}

/* DUMP-REENTRANT name start restart file [segment], as SYSTEM (lane 2, nd-lang
 * docs/measurements/dump-reentrant-bpun-lane2-2026-12-13.md, runs DRB, NTS and SHB; the pages: mon_segment_dump_binary):
 * an empty line, @; LIST-REENTRANT lists the start and restart typed (DR2 5 6: 5B 6B; DR3 -1 -1: 177777B 177777B).
 * Blanks or commas between the parameters (DUMP-REENTRANT,DR5,0,1,(SYSTEM)DRA:BPUN); the file's default type is
 * :BPUN. With the name alone lane 2 asked START ADDRESS (OCT): , RESTART ADDRESS (OCT): and FILE NAME: (no question
 * for the segment name) and made the subsystem; those questions are not built here, so a missing parameter stops by
 * name, as do: another user than SYSTEM, a file that is not there, a segment name a segment has, a subsystem name in
 * the list or longer than 17 (the texts were measured for DUMP-PROGRAM-REENTRANT only), more than five parameters. */
static int run_dump_reentrant(const Fields* f, const char* text, char* why, size_t why_max) {
    unsigned start, restart, n;
    (void)text;
    if (strcmp(mon_session()->user, "SYSTEM") != 0)
        return no(why, why_max, "DUMP-REENTRANT by another user than SYSTEM (not measured)");
    if (f->n > 5) return no(why, why_max, "DUMP-REENTRANT with more than five parameters (not measured)");
    if (f->n < 4 || !field(f, 0)[0] || !field(f, 1)[0] || !field(f, 2)[0] || !field(f, 3)[0])
        return no(why, why_max, "DUMP-REENTRANT with a parameter missing (its questions are not built)");
    const char* name = field(f, 0);
    const char* seg = field(f, 4);
    if (strlen(name) > MON_REENTRANT_NAME_MAX)
        return no(why, why_max, "DUMP-REENTRANT with a subsystem name longer than 17 (not measured)");
    for (size_t i = 0; mon_reentrant_at(i); i++)
        if (strcmp(mon_reentrant_at(i)->name, name) == 0)
            return no(why, why_max, "DUMP-REENTRANT of a subsystem name in the list (not measured)");
    if (!start_field(field(f, 1), &start) || !start_field(field(f, 2), &restart))
        return no(why, why_max, "DUMP-REENTRANT with a start or restart that is not octal digits or -1 (not measured)");
    if (strlen(seg) > MON_SEGMENT_NAME_MAX)
        return no(why, why_max, "DUMP-REENTRANT with a segment name longer than 16 (not measured)");
    const int taken = seg[0] ? mon_segment_number(seg, strlen(seg)) : -1;
    if (taken == MON_SEGMENT_TABLE_NOT_READ) return no(why, why_max, mon_segments_problem());
    if (taken >= 0) return no(why, why_max, "DUMP-REENTRANT to a segment name a segment has (not measured)");
    if (mon_segment_dump_binary(name, start, restart, field(f, 3), seg, &n, why, why_max) != 0)
        return MON_COMMAND_NOT_SUPPORTED;
    return MON_COMMAND_DONE;   /* DR1 to DR8: nothing of its own (the empty line before @ is the prompt's) */
}

/* LIST-REENTRANT, lane 2: the heading, then a line a subsystem, start, restart and segment in octal
 * with B, right-aligned in 16, 8 and 8 columns, three blanks, the name. Lane 2 also listed two
 * "ND-500 STANDARD DOMAIN:" lines first (CAT-CAT5-B, NC-A); ndmonlib keeps no standard domains of
 * the ND-500 monitor, so it has none to list. */
/* LOOK-AT (S3CP LOOKA, 112134B in the L07 carve; new-planc docs/measurements/look-at-carve-2026-12-26.md). On lane 2
 * (MON lane low's boot 244, BACKUP-SYSTEM I05's load mode job) "LOOK-AT SEGMENT DMASEG" printed READY:, then
 * read lines of its own ("10/", a value, ".") until -END. The lines after READY: are a dialogue the host must
 * route to LOOK-AT, as it does for the RT LOADER; no result kind for that exists yet (question Q125, Ronny's).
 * So every form stops by name (BUGS M238); the text users see names only the question. */
static int run_look_at(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)f;
    (void)text;
    snprintf(why, why_max,
             "LOOK-AT is not built yet: the lines it reads after READY: have nowhere to go (question Q125)");
    return MON_COMMAND_NOT_SUPPORTED;
}

/* RT-LOADER: the RT LOADER dialogue begins (mon_rt_loader.h; its start text after the echo, nd-lang
 * docs/measurements/rt-loader-dialogue-2026-12-06.md). Parameters were not measured. */
static int run_rt_loader(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)f;
    /* Text after RT-LOADER (the NOTIS load mode files' "@RT-LOADER Clearing WPPRINN segment"): lane 2 printed the
     * same start text for "RT-LOADER Clearing CCT segment" (nd-lang
     * docs/measurements/reentrant-other-user-define-lane2-2026-12-13.md, run S99B), so the text is not read. */
    (void)text;
    if (mon_rt_loader_begin(why, why_max) != 0) return MON_COMMAND_NOT_SUPPORTED;
    return MON_COMMAND_RT_LOADER;
}

/* The RT program an RT, ABORT or LIST-RT-DESCRIPTION names (mon_rt.h). Measured on lane 2 (nd-lang
 * docs/measurements/rt-commands-lane2-2026-12-06.md, runs RTL3 and RTL4, and the bak corpus):
 * a name no RT program has gives CR LF "ILLEGAL PARAMETER" CR LF CR LF (RT NOSUCHRT, ABORT CHATSER
 * before CHATSER was loaded, LIST-RT-DESCRIPTION XYZ). Not measured, so stopped by name: no name,
 * more than one parameter, and a name that is the start of a known one (whether SINTRAN III takes
 * it as that program). Returns the program; NULL with *r set to what the command returns. */
/* rt_named for a command with `extra` parameters after the name (SET, INTV, PRIOR) */
static MonRtProgram* rt_named_with(const char* command, const Fields* f, int extra, int* r, char* why, size_t why_max);

static MonRtProgram* rt_named(const char* command, const Fields* f, int* r, char* why, size_t why_max) {
    return rt_named_with(command, f, 0, r, why, why_max);
}

static MonRtProgram* rt_named_with(const char* command, const Fields* f, int extra, int* r, char* why, size_t why_max) {
    char name[FIELD_MAX];
    if (f->n > 1 + extra) {
        snprintf(why, why_max, "%s with more than one parameter (not measured)", command);
        *r = MON_COMMAND_NOT_SUPPORTED;
        return NULL;
    }
    upper(field(f, 0), name, sizeof name);
    if (name[0] == '\0') {
        snprintf(why, why_max, "%s without an RT program name (not measured)", command);
        *r = MON_COMMAND_NOT_SUPPORTED;
        return NULL;
    }
    MonRtProgram* p = mon_rt_find(name);
    if (p) return p;
    for (size_t i = 0; mon_rt_at(i); i++) {
        if (strncmp(mon_rt_at(i)->name, name, strlen(name)) == 0) {
            snprintf(why, why_max, "%s of %s, the start of the RT program name %s (not measured)", command, name,
                     mon_rt_at(i)->name);
            *r = MON_COMMAND_NOT_SUPPORTED;
            return NULL;
        }
    }
    *r = refuse_framed(MON_ERR_ILLEGAL_PARAMETER);
    return NULL;
}

/* RT <program>: starts an RT program; the host runs its words (mon_rt.h MonRtHost; sintranx
 * plan-xmsg 5b step 5). What RT does to the description is RTENTRY's, carved (RTENT 011647B,
 * L07 resident common code, RT description offsets from SYMBOL-1-LIST: STADR 10B, SEGM1 11B,
 * ACT1S 14B, INIPR 16B, ACTPR 17B, RTDLG 25B): at 011676B-011701B the register block's P (DPREG,
 * offset 0 of the block X.RTDLG points at) gets STADR; at 011706B-011711B ACT1S/ACT2S get SEGM1/
 * SEGM2 (LDD ,X 11; STD ,X 14) and ACTPR gets INIPR (LDA ,X 16; STA ,X 17). The other registers
 * are not touched: nd-lang run RTL6 (docs/measurements/rt-start-lane2-2026-12-06.md) started REGSA
 * with X T A D L B all 0 the first time and, the second time, with the values it had set before its
 * MON 0. Lane 2 printed CR LF after RT CHATSER (RTL3, RTL4). A segment two as lane 2 started DSDS of
 * DS-LOAD-SW-D04 (nd-lang docs/measurements/test-content-lane2-2026-12-17.md section 8): NPIT 2B, APIT 1B, ring 1,
 * started at once, ACTUAL = INITIAL afterwards; the host runs segment one on page table 2 and segment two on page
 * table 1. Not measured, so stopped by name: RT of a program that runs, a segment two in any other shape (other
 * page tables, another ring, no words on it, READ-PROGFILE's second bank on either segment), NPIT other than APIT
 * without a segment two, a ring other than 2 without one. */
/* The start itself, shared by RT at the @ prompt and RT through 70B (rt_from_program): 0 started, else
 * MON_COMMAND_NOT_SUPPORTED with why set. Nothing printed here. */
static int rt_start(MonRtProgram* p, char* why, size_t why_max) {
    const MonRtHost* h = &mon_system()->rt.host;
    if (!h->start)
        return no(why, why_max, "RT of a loaded RT program: this system does not run RT programs");
    if (p->running) {
        /* RT of a program that waits in HOLD (104B): nd-lang probe RTWT on lane 2 (docs/measurements/
         * rt-of-waiting-rt-lane2-2026-12-19.md): no message, the wait ends at once, the program goes on after its 104B,
         * not started again. The cut is seen by the 104B the wake makes look again (mon_104B_SuspendProgram.c). */
        if (p->hold) {
            p->hold_cut = 1;
            mon_wait_wake();
            return 0;
        }
        if (p->rtwt) return no(why, why_max, "RT of an RT program that waits in 135B RTWT (not measured)");
        return no(why, why_max, "RT of an RT program that runs and is not in HOLD, as one waiting for XMSG or input "
                                "(not measured)");
    }
    if (p->rt_off) return no(why, why_max, "RT of an RT program after RTOFF (not measured)");
    const MonRtSegment* s = mon_rt_segment(p->initial.segment1);
    if (p->initial.segment2 != 0u) {
        const MonRtSegment* s2 = mon_rt_segment(p->initial.segment2);
        if (p->initial.npit != 2u || p->initial.apit != 1u || p->initial.ring != 1u)
            return no(why, why_max, "RT of a program with a segment two other than NPIT 2, APIT 1, ring 1 (not measured)");
        if (!s2 || !s2->image.loaded)
            return no(why, why_max, "RT of a program whose segment two holds no loaded words (not measured)");
        if ((s && s->upper.loaded) || s2->upper.loaded)
            return no(why, why_max, "RT of a program whose segment holds a second bank from READ-PROGFILE (not measured)");
    } else if (s && s->upper.loaded) {
        /* One segment holding READ-PROGFILE's two banks, as UEXPS (nd-lang
         * docs/measurements/rt-loader-ueseg-lane2-2026-12-18.md, runs UE1 and UE3): NPIT 2B, APIT 1B, ring 0, and SINTRAN
         * started it. The segment's pages 100B-137B (the second bank, from 200000B) are page table 2's pages 0-37B, so
         * the host runs the second bank in the normal page table and the first in the alternative one. Other page
         * tables with a second bank are not measured. */
        if (p->initial.npit != 2u || p->initial.apit != 1u)
            return no(why, why_max, "RT of a program whose segment holds a second bank, other than NPIT 2 and APIT 1 (not measured)");
    } else {
        if (p->initial.npit != p->initial.apit)
            return no(why, why_max, "RT of a program whose NPIT and APIT differ (not measured)");
        if (p->initial.ring != 2u) return no(why, why_max, "RT of a program of a ring other than 2 (not measured)");
    }
    if (!s || !s->image.loaded) return no(why, why_max, "RT of a program whose segment one holds no loaded words (not measured)");
    const MonRtLine actual_before = p->actual;
    const uint16_t p_before = p->regs[0];
    p->actual = p->initial;
    p->regs[0] = (uint16_t)p->start_address;
    /* Who started it, before the host runs it (220B DirectOpen of the program reads it). */
    char by_before[sizeof p->started_by];
    memcpy(by_before, p->started_by, sizeof by_before);
    snprintf(p->started_by, sizeof p->started_by, "%s", mon_session()->user);
    if (h->start(h->context, p, why, why_max) != 0) {
        p->actual = actual_before;
        p->regs[0] = p_before;
        memcpy(p->started_by, by_before, sizeof by_before);
        return MON_COMMAND_NOT_SUPPORTED;
    }
    p->running = 1;
    p->started = 1;
    return 0;
}

int mon_rt_start_from_queue(MonRtProgram* p, char* why, size_t why_max) {
    return rt_start(p, why, why_max) == 0 ? 0 : -1;
}

static int run_rt(const Fields* f, const char* text, char* why, size_t why_max) {
    int r = MON_COMMAND_DONE;
    (void)text;
    MonRtProgram* p = rt_named("RT", f, &r, why, why_max);
    if (!p) return r;
    if (rt_start(p, why, why_max) != 0) return MON_COMMAND_NOT_SUPPORTED;
    mon_command_put_text("\r\n");
    return MON_COMMAND_DONE;
}

/* RT through 70B from an ND-100 program (UE-FUNC-C START gives "RT UEXPS"). Lane 2, SYSTEM, nd-lang probe MRTC
 * (docs/measurements/xmsg-200b-plan-2026-12-18.md section 11), every case back at P+1 with A D T X as loaded:
 * RT DUMMY, RT STSIN, RT   DUMMY and RT DUMMY,X printed nothing (the prompt prints CR LF); RT NOSUCH printed
 * CR LF ILLEGAL PARAMETER CR LF (the prompt one CR LF more); RT 12071 (DUMMY's address in octal) printed nothing;
 * RT with no name asked "RT-PROGRAM (NAME OR ADDRESS (OCT)): ". Built: a loaded RT program by its name, with or
 * without one parameter after it, and an unknown name. Not built, so stopped by name: the question, an address,
 * SINTRAN's own RT programs (DUMMY, STSIN: what they do when started is not measured), more than two parameters,
 * and a name that is the start of a known one. The start is RT's own (rt_start). */
static int rt_from_program(const char* params, char* why, size_t why_max) {
    Fields f;
    char name[FIELD_MAX];
    memset(&f, 0, sizeof f);
    if (cut(params ? params : "", &f) != 0 || f.n > 2)
        return no(why, why_max, "RT through 70B with more than two parameters (not measured)");
    upper(field(&f, 0), name, sizeof name);
    if (name[0] == '\0')
        return no(why, why_max, "RT through 70B with no name (SINTRAN asks RT-PROGRAM (NAME OR ADDRESS (OCT)):)");
    if (strspn(name, "01234567") == strlen(name))
        return no(why, why_max, "RT through 70B of an RT program given by its address (not measured)");
    MonRtProgram* p = mon_rt_find(name);
    if (!p) {
        if (mon_rt_table_find(name))
            return no(why, why_max, "RT through 70B of SINTRAN's own RT program (what it does when started is not measured)");
        for (size_t i = 0; mon_rt_at(i); i++)
            if (strncmp(mon_rt_at(i)->name, name, strlen(name)) == 0)
                return no(why, why_max, "RT through 70B of the start of an RT program name (not measured)");
        return refuse(MON_ERR_ILLEGAL_PARAMETER);
    }
    if (rt_start(p, why, why_max) != 0) return MON_COMMAND_NOT_SUPPORTED;
    return MON_COMMAND_DONE;
}

/* ABORT <program>: lane 2 printed CR LF after ABORT CHATSER while CHATSER waited in the time queue
 * (RTL3, RTL4); the host ends the program and calls mon_rt_ended. ABORT COSPO of a passive program that
 * was never started printed CR LF too (nd-lang operator-available-schedule-2026-12-09.md). */
static int run_abort(const Fields* f, const char* text, char* why, size_t why_max) {
    int r = MON_COMMAND_DONE;
    (void)text;
    MonRtProgram* p = rt_named("ABORT", f, &r, why, why_max);
    if (!p) return r;
    const MonRtHost* h = &mon_system()->rt.host;
    /* ABORT of a program in the time queue and not running: out of the queue, CR LF (nd-lang run TQ2 step 3, an
     * INTV program between two starts: no more starts) */
    if (!p->running && p->state == MON_RT_IN_TIME_QUEUE) {
        mon_timeq_remove(p);
        mon_command_put_text("\r\n");
        return MON_COMMAND_DONE;
    }
    if (!p->running && !p->started) {
        mon_command_put_text("\r\n");
        return MON_COMMAND_DONE;
    }
    if (!p->running || !h->abort)
        return no(why, why_max, "ABORT of an RT program that ran and is not running (not measured)");
    h->abort(h->context, p);
    mon_command_put_text("\r\n");
    return MON_COMMAND_DONE;
}

/* SET, INTV, CLADJ and PRIOR at the @ prompt: SINTRAN's command table runs MON 101B, 103B, 112B and 110B with a
 * parameter list (3COMT rows 18, 20, 25, 23; prompts NO. OF UNITS, TIME UNIT, PRIORITY read as decimal: PRIOR
 * TQA,70 gave 106B). nd-lang run TQ2 on lane 2 (docs/time-manager-host-time-2026-12-19.md section 4b): each
 * printed CR LF and the prompt. A missing parameter (SINTRAN then prompts), a unit outside 1-4 and a count
 * below 0 are not measured and stop by name. */
static int time_count_unit(const char* command, const Fields* f, size_t first, int64_t* ticks, char* why,
                           size_t why_max) {
    long count, unit;
    if ((size_t)f->n != first + 2u || !field(f, first)[0] || !field(f, first + 1u)[0]) {
        snprintf(why, why_max, "%s without all its parameters on the line (SINTRAN prompts; not measured)", command);
        return -1;
    }
    if (!decimal(field(f, first), &count) || !decimal(field(f, first + 1u), &unit) || count < 0) {
        snprintf(why, why_max, "%s with a count that is not a decimal number of 0 or more (not measured)", command);
        return -1;
    }
    const int64_t per = mon_timeq_unit_ticks((unsigned)unit);
    if (per < 0) {
        snprintf(why, why_max, "%s with a time unit other than 1-4 (not measured)", command);
        return -1;
    }
    *ticks = (int64_t)count * per;
    return 0;
}

static int run_set(const Fields* f, const char* text, char* why, size_t why_max) {
    int r = MON_COMMAND_DONE;
    int64_t ticks;
    (void)text;
    MonRtProgram* p = rt_named_with("SET", f, 2, &r, why, why_max);
    if (!p) return r;
    if (time_count_unit("SET", f, 1u, &ticks, why, why_max) != 0) return MON_COMMAND_NOT_SUPPORTED;
    mon_timeq_set(p, ticks);   /* SET 040470B: DTIME := ATIME + CLCON(count, unit), bit 11 := 0, TTIMQ */
    mon_command_put_text("\r\n");
    return MON_COMMAND_DONE;
}

static int run_intv(const Fields* f, const char* text, char* why, size_t why_max) {
    int r = MON_COMMAND_DONE;
    int64_t ticks;
    (void)text;
    MonRtProgram* p = rt_named_with("INTV", f, 2, &r, why, why_max);
    if (!p) return r;
    if (time_count_unit("INTV", f, 1u, &ticks, why, why_max) != 0) return MON_COMMAND_NOT_SUPPORTED;
    if (ticks == 0) return no(why, why_max, "INTV with an interval of 0 (not measured)");
    mon_timeq_interval(p, ticks);   /* INTV 040444B: words 6-7 := the interval, bit 12 := 1 */
    mon_command_put_text("\r\n");
    return MON_COMMAND_DONE;
}

/* LIST-TIME-QUEUE: CR LF, then the name of each program in the time queue and CR LF, in the order they are due,
 * then CR LF (nd-lang run TQ6, the raw console bytes on lane 2; manual page 188 rule 2). SINTRAN's own programs
 * (RTSLI and the rest) are not in ndmonlib's queue, so they are not listed (BUGS.md M171). Not measured, so they
 * stop by name: an empty queue, a parameter, more than 16 names (the manual lists them in columns then), and a background program
 * with no background description (no name to print). */
static int run_list_time_queue(const Fields *f, const char *text, char *why, size_t why_max)
{
    enum
    {
        COLUMN_LIMIT = 16
    };
    const char *names[COLUMN_LIMIT];
    (void)text;
    if (f->n > 0 && f->f[0][0] != '\0')
    {
        return no(why, why_max, "LIST-TIME-QUEUE with a parameter (not measured)");
    }
    const size_t count = mon_timeq_list(names, COLUMN_LIMIT);
    if (count == 0)
    {
        /* BUGS.md M171: real SINTRAN always lists its own periodic programs (boot 197: RTSLI, TIMRT, MTSERV, BPTMP,
         * PROMAN, XMFIDO, BOPCOM, NKNAME, NKSERV), so an empty listing was never measured */
        return no(why, why_max,
                  "LIST-TIME-QUEUE with no program in the time queue (SINTRAN's own programs are not run here)");
    }
    if (count > COLUMN_LIMIT)
    {
        return no(why, why_max,
                  "LIST-TIME-QUEUE of more than 16 programs: the columns are not measured");
    }
    for (size_t i = 0; i < count; i++)
    {
        if (!names[i])
        {
            return no(why, why_max,
                      "LIST-TIME-QUEUE: a background program waits with no background description "
                      "(no name to list; not measured)");
        }
    }
    mon_command_put_text("\r\n");
    for (size_t i = 0; i < count; i++)
    {
        mon_command_put_text(names[i]);
        mon_command_put_text("\r\n");
    }
    mon_command_put_text("\r\n");
    return MON_COMMAND_DONE;
}

static int run_cladj(const Fields* f, const char* text, char* why, size_t why_max) {
    int64_t ticks;
    (void)text;
    if (time_count_unit("CLADJ", f, 0u, &ticks, why, why_max) != 0) return MON_COMMAND_NOT_SUPPORTED;
    /* CLADJ 041037B: the calendar on by the time, and every clock-time wait moved with it */
    if (ticks % 50 != 0) return no(why, why_max, "CLADJ by a time that is not whole seconds (not built)");
    if (mon_clock_is_deterministic()) return no(why, why_max, "CLADJ on a pinned clock (not built)");
    mon_system()->clock_offset += ticks / 50;   /* the offset mon_clock_now adds (mon_clock.h, as mon_clock_set) */
    mon_timeq_clock_moved(ticks);
    mon_command_put_text("\r\n");
    return MON_COMMAND_DONE;
}

static int run_prior(const Fields* f, const char* text, char* why, size_t why_max) {
    int r = MON_COMMAND_DONE;
    long prio;
    (void)text;
    MonRtProgram* p = rt_named_with("PRIOR", f, 1, &r, why, why_max);
    if (!p) return r;
    if (f->n != 2 || !field(f, 1)[0]) return no(why, why_max, "PRIOR without its priority on the line (not measured)");
    if (!decimal(field(f, 1), &prio) || prio < 0 || prio > 255)
        return no(why, why_max, "PRIOR with a priority that is not a decimal number 0-255 (not measured)");
    p->initial.priority = (unsigned)prio;   /* TQ2: INITIAL and ACTUAL both 106B after PRIOR TQA,70 */
    p->actual.priority = (unsigned)prio;
    mon_command_put_text("\r\n");
    return MON_COMMAND_DONE;
}

/* LIST-RT-DESCRIPTION <program>. The screen of a program RT has never started, as RTL4 showed it
 * for CHATSER after EXIT-LOADER: the state line, the heading, INITIAL and ACTUAL (segments 1 and 2
 * as %7oB, REENT blank, NPIT %13oB, APIT %4oB, RING %4o, PRIORITY %8oB), START ADDRESS %7oB,
 * the CPU time in basic time units (%5u; "UNIT" for 1, "UNITS" for 0 and 2, RTL3), the register
 * heading and eight registers %06o, then an empty line. A started program shows its wait state,
 * LAST STARTED, its registers and more (RTL3, RTL4); none runs in ndmonlib, so that stops by name. */
static int run_list_rt_description(const Fields* f, const char* text, char* why, size_t why_max) {
    int r = MON_COMMAND_DONE;
    char line[128];
    char name[FIELD_MAX];
    Fields one = *f;
    (void)text;
    /* Lane 2, boot 191 (row LRTD1, ~/mlow-keep/b191-session.log, 2026-12-26): LIST-RT-DESCRIPTION XMFIDO,X gave the
     * XMFIDO screen, so a second parameter is passed over; no name asks "RT-PROGRAM (NAME OR ADDRESS (OCT)): " (the
     * row's question) and the name typed there gives the same screen; XMF, the start of XMFIDO, gave CR LF
     * "ILLEGAL PARAMETER" CR LF CR LF, as a name no program has. */
    if (one.n > 1) one.n = 1;
    upper(field(&one, 0), name, sizeof name);
    if (name[0] == '\0')
        return no(why, why_max, "LIST-RT-DESCRIPTION with an empty answer to RT-PROGRAM (not measured)");
    /* An address in octal. Lane 2 boot 519 (row MLB-RTD3, ~/mlow-keep/b519-transcript.txt): 147421, where no RT
     * description is, printed nothing of its own. An address inside the table of RT descriptions (here ndmonlib's own,
     * MON_RT_TABLE_BASE + 26B a place, mon_rt.h) was not measured: what real prints for one, or for an address between
     * two descriptions, is not known, so that stops by name. */
    if (strspn(name, "01234567") == strlen(name)) {
        const unsigned long at = strtoul(name, NULL, 8);
        const unsigned long end = MON_RT_TABLE_BASE + 026ul * MON_RT_PROGRAMS_MAX;
        if (strlen(name) > 6u || at > 0177777ul)
            return no(why, why_max, "LIST-RT-DESCRIPTION of an octal number above 177777B (not measured)");
        if (at >= MON_RT_TABLE_BASE && at < end)
            return no(why, why_max, "LIST-RT-DESCRIPTION of an address in the RT description table (not measured)");
        return MON_COMMAND_DONE;
    }
    /* A background program (BAKnn), which LIST-RT-PROGRAMS lists: lane 2 boot 191 printed BACKGROUND PROGRAM, its
     * wait state, TIMESLICED and CLASS, LAST STARTED, its registers and its reserved datafields, which are not kept
     * here, so it stops by name (BUGS.md M240). Before, it gave ILLEGAL PARAMETER, as a name no program has. */
    {
        const MonSystem* sys = mon_system();
        for (size_t i = 0; i < sys->background_rt_count; i++) {
            if (strcmp(sys->background_rt[i].name, name) == 0)
                return no(why, why_max, "LIST-RT-DESCRIPTION of a background program: its screen is not kept here");
        }
    }
    if (!mon_rt_find(name)) return refuse_framed(MON_ERR_ILLEGAL_PARAMETER);
    const MonRtProgram* p = rt_named("LIST-RT-DESCRIPTION", &one, &r, why, why_max);
    if (!p) return r;
    if (p->started || p->state != MON_RT_PASSIVE)
        return no(why, why_max, "LIST-RT-DESCRIPTION of an RT program that RT has started (not built)");
    /* the seventh column says RTOFF after RTOFF (COSPO on lane 2, operator-available-schedule-2026-12-09.md) */
    mon_command_put_text(p->rt_off ? "\r\nPASSIVE    ........  ......  ....  ....  .....  .....  RTOFF  .....\r\n"
                                   : "\r\nPASSIVE    ........  ......  ....  ....  .....  .....  .....  .....\r\n");
    mon_command_put_text("\r\n       SEGMENTS 1  AND  2    REENT  NPIT APIT RING PRIORITY \r\n");
    for (int i = 0; i < 2; i++) {
        const MonRtLine* l = i == 0 ? &p->initial : &p->actual;
        snprintf(line, sizeof line, "%s:%7oB%7oB%13oB%4oB%4o%8oB\r\n", i == 0 ? "INITIAL  " : "ACTUAL   ",
                 l->segment1, l->segment2, l->npit, l->apit, l->ring, l->priority);
        mon_command_put_text(line);
    }
    snprintf(line, sizeof line, "\r\nSTART ADDRESS:%7oB\r\n", p->start_address);
    mon_command_put_text(line);
    snprintf(line, sizeof line, "ND-100 CPU TIME USED:%5llu BASIC TIME %s\r\n", (unsigned long long)p->cpu_units,
             p->cpu_units == 1u ? "UNIT" : "UNITS");
    mon_command_put_text(line);
    mon_command_put_text("\r\n   P      X      T      A      D      L      S      B      \r\n");
    for (int i = 0; i < 8; i++) {
        snprintf(line, sizeof line, " %06o", p->regs[i]);
        mon_command_put_text(line);
    }
    mon_command_put_text("\r\n\r\n");
    return MON_COMMAND_DONE;
}

/* ---- LIST-SEGMENT, LIST-SPOOLING-QUEUE, LIST-SPOOLING-FORM, LIST-REMOTE-QUEUE, LIST-TITLE, LIST-EXECUTION-QUEUE ----
 * Lane 2, boot 192 (row LST1, user SYSTEM on terminal 1, ~/mlow-keep/b192-session.log offsets 2104 to 3004,
 * 2026-12-26; new-planc docs/measurements/list-commands-2026-12-26.md). Each asks its question when no parameter is
 * given; only the empty answer was measured (BUGS.md M234). */

/* An empty answer typed at the row's first question, the one case boot 192 measured. */
static bool empty_answer(const Fields* f) {
    return f->n <= 1 && field(f, 0)[0] == '\0' && (f->answered & 1u) != 0;
}

/* LIST-SEGMENT: "SEGMENT (NAME OR NUMBER (OCT)): "; empty, "ILLEGAL SEGMENT NUMBER" CR LF with no line before it.
 * LIST-SEGMENT 1 printed SINTRAN's own segment table (FIRST PAGE, LENGTH, SEGMENT FILE, MASS. ADR, the page
 * bits), which ndmonlib does not keep: stops by name. */
static int run_list_segment(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)text;
    if (empty_answer(f)) {
        mon_command_put_text("ILLEGAL SEGMENT NUMBER\r\n");
        return MON_COMMAND_DONE;
    }
    /* A name on the command line that no segment has, in SINTRAN's own names or in the host's segment list
     * (mon_segment_number_sixbit looks in both, as UNFIX does): lane 2, boot 772 (row MLA-PICD1, LIST-SEGMENT PICD01
     * as SYSTEM, ~/mlow-keep/b772-session.log line 178) printed CR LF "ILLEGAL SEGMENT NAME" CR LF CR LF. A number,
     * a name that a segment has, and the name typed as the answer to the question were not measured: they stop. */
    const char* name = field(f, 0);
    if (f->n == 1 && (f->answered & 1u) == 0 && name[0] != '\0' && !isdigit((unsigned char)name[0]) &&
        mon_segment_number_sixbit(name, strlen(name)) == -1)
        return refuse_framed(MON_ERR_ILLEGAL_SEGMENT_NAME);
    return no(why, why_max, "LIST-SEGMENT of a segment: SINTRAN's own segment table, not kept here"); /* BUGS.md M234 */
}

/* LIST-SPOOLING-QUEUE and LIST-SPOOLING-FORM: "PERIPHERAL FILE NAME: "; empty, CR LF "AMBIGUOUS FILE NAME" CR LF. */
static int run_list_spooling(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)text;
    if (empty_answer(f)) return refuse(MON_ERR_AMBIGUOUS_FILE_NAME);
    return no(why, why_max, "LIST-SPOOLING-QUEUE or LIST-SPOOLING-FORM of a peripheral file (not measured)"); /* BUGS.md M234 */
}

/* LIST-REMOTE-QUEUE: "REMOTE COMPUTER: "; empty, CR LF "AMBIGUOUS FILE NAME" CR LF CR LF. */
static int run_list_remote_queue(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)text;
    if (empty_answer(f)) return refuse_framed(MON_ERR_AMBIGUOUS_FILE_NAME);
    return no(why, why_max, "LIST-REMOTE-QUEUE of a remote computer (not measured)"); /* BUGS.md M234 */
}

/* LIST-TITLE printed the start-up title block (version, configuration, generation, revision, CPU type and number,
 * generated date), then @ with no empty line. Which system's values go there is not decided (M234). */
static int run_list_title(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)f;
    (void)text;
    return no(why, why_max, "LIST-TITLE: the system's title block is not kept here"); /* BUGS.md M234 */
}

/* LIST-EXECUTION-QUEUE printed one RT program name a line, then an empty line: SINTRAN's execution queue, which
 * ndmonlib does not keep (as LIST-RT-PROGRAMS' READY, M106). */
static int run_list_execution_queue(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)f;
    (void)text;
    return no(why, why_max, "LIST-EXECUTION-QUEUE: SINTRAN's execution queue is not kept here"); /* BUGS.md M234 */
}

/* ---- LIST-RT-PROGRAMS, LIST-SERVERS, LIST-RT-ACCOUNT ----
 * S3CP routines LRTPR 072744B, LSSRV 107053B and 122403B (L07 command table records 052643B, 053557B, 053713B), carved
 * in NDInsight .../versions/L-VSX-500/re/command-processor/LIST-RT/README.md and measured on lane 2 (nd-lang
 * docs/measurements/list-rt-commands-2026-12-09.md, command file LRT1 as SYSTEM on terminal 1). By the owner's
 * decision of 2026-12-09 the layout is SINTRAN III's and the contents are this system's own: the RT descriptions
 * ndmonlib holds (the terminals' background programs, the RT-LOADER's programs) and the XMSG names registered with
 * XROUT here. A value ndmonlib does not keep stops the command by name before anything is printed (BUGS.md M106). */

/* The heading of LIST-RT-PROGRAMS: the text at 072657B, "$$" two line ends [byte]. */
#define LRT_HEADING "  NAME  RT-DESC  PRIOR STATUS    P-REG  T.LEFT  INTERV   ACTUAL SEGM\r\n\r\n"

/* One LIST-RT-PROGRAMS line of an RT-LOADER program (MonRtProgram), as LRTPR prints a description (072754B-073075B):
 * the name in 8 characters, blanks in front (036530B: a 0 character becomes a space); the address %7oB (040325B);
 * PRITY, word 3, in decimal in 7 (040413B); the state text of 8 characters (031522B: " RTWAIT ", " PASSIVE",
 * " IO-WAIT", " READY  ", " W-QUEUE"); the P register, word 0 of the register block RTDLG points at, %7oB; the time
 * left and the interval, 7 spaces each (031553B) when the program is not in the time queue (TLINK 0) and not
 * periodic (STATU bit 12); ACT2S (word 15B) then ACT1S (word 14B), %7oB each; " RTOFF" when STATU bit 9 is set;
 * the line end (026750B). Column widths measured on lane 2 (LRT1). 0, or -1 with why. */
static int lrt_loader_line(const MonRtProgram* p, char* line, size_t size, char* why, size_t why_max) {
    if (strlen(p->name) > 8u) {
        snprintf(why, why_max, "LIST-RT-PROGRAMS of %s, a name of more than 8 characters (SINTRAN III keeps 8)", p->name);
        return -1;
    }
    if (p->running || p->repeat || p->state != MON_RT_PASSIVE) {
        /* READY, W-QUEUE, RTWAIT and the time left need the queues SINTRAN III keeps (WLINK, TLINK, DTIM);
         * ndmonlib keeps none of them (BUGS.md M106) */
        snprintf(why, why_max, "LIST-RT-PROGRAMS while the RT program %s runs or waits (its queue and time left are not "
                               "kept)", p->name); /* BUGS.md M106 */
        return -1;
    }
    snprintf(line, size, "%8s%7oB%7u PASSIVE%7oB              %7oB%7oB%s\r\n", p->name, p->address & 0177777u,
             p->actual.priority, p->regs[0], p->actual.segment2, p->actual.segment1, p->rt_off ? " RTOFF" : "");
    return 0;
}

/* LIST-RT-PROGRAMS <output file>: OUTPUT FILE: when missing; an empty answer and TERMINAL the terminal; a second
 * parameter is passed over (TERMINAL,X listed the same); a file that is not there: NO SUCH FILE NAME framed; "NAME"
 * a new file, with the same text as the terminal (LRTX:SYMB taken off the pack). The heading, then one line for each
 * RT description whose name the RT loader knows, in the order of their addresses (the walk 072754B-073101B steps 26B
 * from the first description to M[004323B]). */
/* One LIST-RT-PROGRAMS line of a terminal's background program BAKnn, in the layout of lrt_loader_line, from its
 * time-slicer record (mon_slicer.h): PRITY (word 3) in decimal; the state ( READY  while it runs, IO-WAIT while it
 * waits for input, PASSIVE never logged in or logged out); the P register and ACT2S, ACT1S (0 when no ND-100 program of
 * the terminal runs: sintranx's @ prompt is host code, mon_slicer_refresh). A background program is never in the time
 * queue, so T.LEFT and INTERV are blank, as lane 2 printed every BAKnn line (LRT1, bak corpus fourth 03.out). */
static void lrt_background_line(MonRtDescription* rt, char* line, size_t size) {
    static const char* const k_state[] = {" PASSIVE", " READY  ", " IO-WAIT"};
    mon_slicer_refresh(rt);
    const MonSlicerRecord* r = &rt->slicer;
    snprintf(line, size, "%8s%7oB%7u%s%7oB              %7oB%7oB\r\n", rt->name, rt->address & 0177777u,
             (unsigned)r->prity, k_state[r->state], r->p, r->act2s, r->act1s);
}

/* The next description in address order after `after` (0: the first): an RT-LOADER program or a BAKnn. */
static const void* lrt_next(uint32_t after, bool* background) {
    const MonSystem* sys = mon_system();
    const void* best = NULL;
    uint32_t best_at = 0x10000u;
    for (size_t i = 0; mon_rt_at(i); i++) {
        const uint32_t a = mon_rt_at(i)->address & 0177777u;
        if (a > after && a < best_at) {
            best = mon_rt_at(i);
            best_at = a;
            *background = false;
        }
    }
    for (size_t i = 0; i < sys->background_rt_count; i++) {
        const uint32_t a = sys->background_rt[i].address;
        if (a > after && a < best_at) {
            best = &sys->background_rt[i];
            best_at = a;
            *background = true;
        }
    }
    return best;
}

static int run_list_rt_programs(const Fields* f, const char* text, char* why, size_t why_max) {
    const char* out = field(f, 0);
    char line[160];
    int r;
    bool bg = false;
    (void)text;
    /* every line is checked before anything is printed, so a stop leaves the terminal as it was */
    for (size_t i = 0; mon_rt_at(i); i++) {
        if (lrt_loader_line(mon_rt_at(i), line, sizeof line, why, why_max) != 0) return MON_COMMAND_NOT_SUPPORTED;
    }
    const bool to_file = out[0] && !output_is_terminal(out);
    MonCommandLines lines = {0};
    MonCommandLines* to = to_file ? &lines : NULL;
    mon_command_put_line(to, LRT_HEADING);
    /* in the order of their addresses (the walk 072754B-073101B steps 26B through the descriptions) */
    uint32_t at = 0;
    for (const void* d = lrt_next(0, &bg); d; d = lrt_next(at, &bg)) {
        if (bg) {
            MonRtDescription* rt = (MonRtDescription*)d;
            at = rt->address;
            lrt_background_line(rt, line, sizeof line);
        } else {
            const MonRtProgram* p = d;
            at = p->address & 0177777u;
            (void)lrt_loader_line(p, line, sizeof line, why, why_max);
        }
        mon_command_put_line(to, line);
    }
    if (to_file) {
        r = output_write(out, &lines, why, why_max);   /* LIST-RT-PROGRAMS NOSUCHFILE: NO SUCH FILE NAME */
        free(lines.buf);
        if (r < 0) return MON_COMMAND_NOT_SUPPORTED;
        if (r > 0) return refuse_framed((uint32_t)r);
    }
    /* lane 2 (LRT1): an empty line at the terminal after the list, to the terminal or to a file ("LRTX"); the
     * file ends with the last line's line end. Where S3CP prints it (the exit after 073102B) is not read. */
    mon_command_put_text("\r\n");
    return MON_COMMAND_DONE;
}

/* LIST-SERVERS <output file>: the question and the file as LIST-RT-PROGRAMS (LRT1). LSSRV prints 4 spaces (026736B)
 * and "INDEX   START-CODE    PROGRAM    VERSION" (107026B); for each server a line end first, then INDEX and
 * START-CODE %7oB with a space between, 9 spaces, the RT program's name with no blanks (036475B skips 0 characters),
 * 5 spaces and the version text from the server's segment; after the last one a line end (107161B).
 * The servers LSSRV walks are S3CP's server table at 106660B, not XMSG's names: pairs { RT description, start code
 * in bits 0-5 }, an entry of 0 passed over, ended by 177777B. In the L07 carve (003-S3CP) it holds NKSERV 014513B
 * code 2, NKNAME 014541B 0, PROMAN 014615B 2, EVMESG 014643B 0, BOPCOM 014671B 2, MTSERV 014717B 2, the six lines
 * lane 2 printed in that order (NDInsight .../L-VSX-500/re/command-processor/LIST-RT/README.md section 4a). The table
 * is fixed when the system is generated. This system has no server RT programs, so its table is empty and LSSRV
 * prints the heading and the line end, whatever XMSG names are registered (BUGS.md M106). */
static int run_list_servers(const Fields* f, const char* text, char* why, size_t why_max) {
    const char* out = field(f, 0);
    int r;
    (void)text;
    const bool to_file = out[0] && !output_is_terminal(out);
    MonCommandLines lines = {0};
    mon_command_put_line(to_file ? &lines : NULL, "    INDEX   START-CODE    PROGRAM    VERSION\r\n");
    if (to_file) {
        r = output_write(out, &lines, why, why_max);   /* LIST-SERVERS NOSUCHFILE: NO SUCH FILE NAME */
        free(lines.buf);
        if (r < 0) return MON_COMMAND_NOT_SUPPORTED;
        if (r > 0) return refuse_framed((uint32_t)r);
    }
    mon_command_put_text("\r\n");   /* lane 2 (LRT1): an empty line at the terminal, as LIST-RT-PROGRAMS */
    return MON_COMMAND_DONE;
}

/* RTPROJ:DATA, the RT-program to project file of the accounting manual ND-10315B table II: blocks of 14B (12) words
 * (S3CP sets the block size with MON 76B, 122174B and 122425B); block 0 word 1 = the number of the last block; block
 * n: words 1-4 the RT program name, words 5-12 the project name, ASCII padded with spaces (nd-lang
 * docs/measurements/rt-accounting-2026-12-12.md section 1, ACC2 on lane 2). */
#define RTPROJ_BLOCK_BYTES 24u
#define RTPROJ_NAME_BYTES 8u
#define RTPROJ_PROJECT_BYTES 16u

/* The whole of RTPROJ:DATA in *p (caller frees). 0; MON_ERR_NO_SUCH_FILE_NAME when it is not there; -1 with why. */
static int rtproj_load(uint8_t** p, size_t* n, uint32_t* pages, char* why, size_t why_max) {
    char path[1024], fwhy[200];
    *p = NULL;
    *n = 0u;
    const int r = mon_file_host_path("RTPROJ:DATA", "DATA", path, sizeof path, fwhy, sizeof fwhy);
    if (r == MON_ERR_NO_SUCH_FILE_NAME) return r;
    if (r != 0) {
        snprintf(why, why_max, "RTPROJ:DATA looked up gave %d (%s); only NO SUCH FILE NAME is measured", r, fwhy);
        return -1;
    }
    if (mon_file_host_pages(path, pages, fwhy, sizeof fwhy) != 0) {
        snprintf(why, why_max, "the pages of RTPROJ:DATA: %s", fwhy);
        return -1;
    }
    if (*pages == 0u) return 0;
    if (mon_file_host_load(path, 1u << 20, p, n) != 0) {
        snprintf(why, why_max, "RTPROJ:DATA could not be read");
        return -1;
    }
    return 0;
}

/* START-RT-ACCOUNT <rt program> (S3CP table row 224, 122146B, SAA 1) and STOP-RT-ACCOUNT <rt program> (row 226,
 * 122150B, SAA 0): one routine, as carved in 003-S3CP 122146B-122373B: reserve and open RTPROJ:DATA (MON 122B, 50B),
 * block size 14B (76B), read block 0, the count must be above 0 (122206B), GRTDA (151B) of the name, the
 * description address in the range of 122313B-122314B, then the name looked for block by block (122246B-122275B);
 * not found: "RT PROG NOT IN FILE" (122276B); found: the block kept in the description (122320B). Lane 2 (nd-lang
 * docs/measurements/rt-accounting-2026-12-12.md section 2, ACC2): a program in the file, an empty line; again, the
 * same; a system RT program or a name no RT program has, an empty line and ILLEGAL RT REFERENCE; one in the range
 * but not in the file, an empty line and RT PROG NOT IN FILE; no name, the question "RT PROGRAM:" (the S3CP text
 * at 033636B ends there, no space) and for an empty answer ILLEGAL RT REFERENCE; STOP of a started program takes it
 * off the list, STOP of one not started (in the file) an empty line, no message.
 * Section 5 (ACC3), the same for START and STOP: no RTPROJ:DATA, an empty line, "ACCOUNTING ERROR: FILE SYSTEM
 * ERROR:", NO SUCH FILE NAME and an empty line (LIST-RT-ACCOUNT's form); a file of 0 pages, the same with NO SUCH
 * PAGE; block 0's count 0, an empty line and NO RT PROJECTS DEFINED; STOP's messages are START's; a second
 * parameter is not read (START-RT-ACCOUNT DMASRV,DMAFR started DMASRV only).
 * The range: on lane 2 the descriptions from 14773B (DMASRV) up to below 23337B (BAK01) - the RT programs loaded
 * after the system's own. Here those are the RT LOADER's programs (mon_rt.h), so a name in mon_rt is in the range
 * and every other name (BAKnn, no such program) is ILLEGAL RT REFERENCE, as BAK01 and NOSUCH were on lane 2.
 * A name over 8 letters: 122226B-122243B take the name from GRPAR (146006B) with OREAD (027227B) for at most 8
 * bytes (X from -10B, JNC), stop at the ' that ends it, and fill the rest with spaces with OWRIT (027252B); the
 * block search (122256B-122270B) compares 4 words. So only the first 8 letters are compared; GRTDA (151B) before it
 * had the whole name.
 * A file shorter than its count: each block is read with RFILE (MON 117B, 122253B), and an error goes to 122363B,
 * the path the 0-page file takes (ACC3: NO SUCH PAGE framed after ACCOUNTING ERROR: FILE SYSTEM ERROR:). What 117B
 * gives past the end is ndmonlib's 117B rule, measured on lane 2 (mon_117B_ReadFromFile.c, probes MONPO, MONPT): a
 * block inside the last page reads 0 after the file's bytes, one at or after the end of the last page gives NO
 * SUCH PAGE, one running past the end of the last page is not measured and stops by name. */
static int rtproj_block(const uint8_t* bytes, size_t n, unsigned b, uint8_t out[RTPROJ_BLOCK_BYTES]) {
    const uint64_t at = (uint64_t)b * RTPROJ_BLOCK_BYTES;
    const uint64_t pages_end = ((uint64_t)n + 2047u) / 2048u * 2048u;
    if (at >= pages_end) return MON_ERR_NO_SUCH_PAGE;
    if (at + RTPROJ_BLOCK_BYTES > pages_end) return -1;
    memset(out, 0, RTPROJ_BLOCK_BYTES);
    if (at < n) memcpy(out, bytes + at, (size_t)((n - at) < RTPROJ_BLOCK_BYTES ? (n - at) : RTPROJ_BLOCK_BYTES));
    return 0;
}

static int rt_account(int start, const Fields* f, char* why, size_t why_max) {
    const char* command = start ? "START-RT-ACCOUNT" : "STOP-RT-ACCOUNT";
    char name[FIELD_MAX];
    uint8_t* bytes = NULL;
    size_t n = 0u;
    uint32_t pages = 0u;
    int r;
    upper(field(f, 0), name, sizeof name);
    r = rtproj_load(&bytes, &n, &pages, why, why_max);
    if (r == MON_ERR_NO_SUCH_FILE_NAME) {
        mon_command_put_text("\r\nACCOUNTING ERROR: FILE SYSTEM ERROR:");
        return refuse_framed(MON_ERR_NO_SUCH_FILE_NAME);
    }
    if (r != 0) return MON_COMMAND_NOT_SUPPORTED;
    if (pages == 0u) {
        mon_command_put_text("\r\nACCOUNTING ERROR: FILE SYSTEM ERROR:");
        return refuse_framed(MON_ERR_NO_SUCH_PAGE);
    }
    const unsigned count = n >= 2u ? ((unsigned)bytes[0] << 8) | bytes[1] : 0u;
    if (count == 0u) {
        free(bytes);
        mon_command_put_text("\r\nNO RT PROJECTS DEFINED\r\n");
        return MON_COMMAND_DONE;
    }
    if (count >= 0100000u) {
        free(bytes);
        snprintf(why, why_max, "%s: RTPROJ:DATA's count %o is negative (not measured)", command, count);
        return MON_COMMAND_NOT_SUPPORTED;
    }
    MonRtProgram* p = name[0] ? mon_rt_find(name) : NULL;
    const char* message = NULL;
    unsigned block = 0u;
    if (!p) {
        message = "ILLEGAL RT REFERENCE";
    } else {
        char padded[RTPROJ_NAME_BYTES];
        const size_t len = strlen(name) < RTPROJ_NAME_BYTES ? strlen(name) : RTPROJ_NAME_BYTES;
        memset(padded, ' ', sizeof padded);
        memcpy(padded, name, len);   /* the first 8 letters (122226B-122243B) */
        for (unsigned b = 1u; b <= count && block == 0u; b++) {
            uint8_t blk[RTPROJ_BLOCK_BYTES];
            const int e = rtproj_block(bytes, n, b, blk);
            if (e < 0) {
                free(bytes);
                snprintf(why, why_max, "%s: block %u of RTPROJ:DATA runs past the end of the last page (117B not "
                         "measured there)", command, b);
                return MON_COMMAND_NOT_SUPPORTED;
            }
            if (e != 0) {
                free(bytes);
                mon_command_put_text("\r\nACCOUNTING ERROR: FILE SYSTEM ERROR:");
                return refuse_framed(e);
            }
            if (memcmp(blk, padded, RTPROJ_NAME_BYTES) == 0) block = b;
        }
        if (block == 0u) message = "RT PROG NOT IN FILE";
    }
    free(bytes);
    mon_command_put_text("\r\n");
    if (message) {
        mon_command_put_text(message);
        mon_command_put_text("\r\n");
        return MON_COMMAND_DONE;
    }
    p->account_block = start ? block : 0u;
    return MON_COMMAND_DONE;
}

static int run_start_rt_account(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)text;
    return rt_account(1, f, why, why_max);
}

static int run_stop_rt_account(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)text;
    return rt_account(0, f, why, why_max);
}

/* The time LIST-RT-ACCOUNT prints for every program. Owner's decision (nd-lang rt-accounting-2026-12-12.md, the
 * opening lines): this system keeps no RT accounting and prints a small fixed number in place of real figures; 0 is
 * what lane 2 printed (its accounting clock was not running). Real accounting is not built: BUGS.md M106. */
#define RT_ACCOUNT_FIXED_SECONDS 0u

/* LIST-RT-ACCOUNT: 122403B prints "$NOT IMPLEMENTED" (122135B) when the resident word 007247B is 177777B, else
 * reserves, opens a file whose name is put in 146206B at run time and reads it entry by entry (MON 117B). On lane 2
 * the command never printed NOT IMPLEMENTED, so this system does as lane 2 did. The file is RTPROJ:DATA, the
 * RT-program to project file of the accounting manual ND-10315B (nd-lang
 * docs/measurements/list-rt-commands-2026-12-09.md section 3, command file LRA1 as SYSTEM on lane 2): with no
 * RTPROJ:DATA every form (no parameter, DUMMY, TERMINAL, X,Y) printed an empty line, "ACCOUNTING ERROR: FILE SYSTEM
 * ERROR:" (121124B), NO SUCH FILE NAME and an empty line, with no question; an empty RTPROJ:DATA (0 pages) gave an
 * empty line; ACCOUNTS:DATA and PROJNAM:DATA made no difference. Only RT and SYSTEM may give the command, so the
 * file is looked up in the user's own directory (SYSTEM). Whether S3CP names (SYSTEM) itself is not measured: on
 * lane 2 the user was SYSTEM.
 * With entries (rt-accounting-2026-12-12.md section 3, ACC2): an empty line, then one line for each accounted
 * program: the name from its RTPROJ:DATA block (8 as stored), 3 spaces, the project (16 as stored), the program's
 * own name right-aligned in 11, the time right-aligned in 7, " SECS", CR LF. 122403B walks the RT descriptions in
 * order (index * 26B + 14773B) and reads the block each accounted one points at; on lane 2 file order and
 * description order were the same, so the order here is mon_rt's (description order). A parameter is not read
 * (TERMINAL gave the same). Names over 11 letters are not measured and stop by name. */
static int run_list_rt_account(const Fields* f, const char* text, char* why, size_t why_max) {
    uint8_t* bytes = NULL;
    size_t n = 0u;
    uint32_t pages = 0u;
    char line[96];
    (void)f;
    (void)text;
    const int r = rtproj_load(&bytes, &n, &pages, why, why_max);
    if (r == MON_ERR_NO_SUCH_FILE_NAME) {
        mon_command_put_text("\r\nACCOUNTING ERROR: FILE SYSTEM ERROR:");
        return refuse_framed(MON_ERR_NO_SUCH_FILE_NAME);
    }
    if (r != 0) return MON_COMMAND_NOT_SUPPORTED;
    for (size_t i = 0; mon_rt_at(i); i++) {
        const MonRtProgram* p = mon_rt_at(i);
        if (p->account_block == 0u) continue;
        if ((size_t)(p->account_block + 1u) * RTPROJ_BLOCK_BYTES > n || strlen(p->name) > 11u) {
            free(bytes);
            snprintf(why, why_max, "LIST-RT-ACCOUNT of %s: its block %u of RTPROJ:DATA is gone or its name is over 11 "
                     "letters (not measured)", p->name, p->account_block);
            return MON_COMMAND_NOT_SUPPORTED;
        }
    }
    mon_command_put_text("\r\n");
    for (size_t i = 0; mon_rt_at(i); i++) {
        const MonRtProgram* p = mon_rt_at(i);
        if (p->account_block == 0u) continue;
        const uint8_t* b = bytes + (size_t)p->account_block * RTPROJ_BLOCK_BYTES;
        snprintf(line, sizeof line, "%.8s   %.16s%11s%7u SECS\r\n", (const char*)b,
                 (const char*)(b + RTPROJ_NAME_BYTES), p->name, RT_ACCOUNT_FIXED_SECONDS);
        mon_command_put_line(NULL, line);
    }
    free(bytes);
    return MON_COMMAND_DONE;
}

/* RTON <program>, RTOFF <program>: the commands are MON 136B and 137B (L07 command table 052273B, 052277B), so the
 * flag is the one those calls set (mon_136B_EnableRTStart.c). Lane 2 (nd-lang
 * operator-available-schedule-2026-12-09.md): RTON COSPO and RTOFF COSPO printed an empty line, also when the flag
 * was already so; a name no RT program has, ILLEGAL PARAMETER (rt_named); RTON alone asked
 * "RT-PROGRAM (NAME OR ADDRESS (OCT)): ". An octal address is not measured and stops by name. */
static int rt_on_off(const char* command, const Fields* f, int off, char* why, size_t why_max) {
    int r = MON_COMMAND_DONE;
    if (f->n > 0 && isdigit((unsigned char)field(f, 0)[0]))
        return no(why, why_max, "RTON/RTOFF with an RT description address (not measured)");
    MonRtProgram* p = rt_named(command, f, &r, why, why_max);
    if (!p) return r;
    p->rt_off = off;
    mon_command_put_text("\r\n");
    return MON_COMMAND_DONE;
}

static int run_rton(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)text;
    return rt_on_off("RTON", f, 0, why, why_max);
}

static int run_rtoff(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)text;
    return rt_on_off("RTOFF", f, 1, why, why_max);
}

/* UNFIX <segment>, as SYSTEM (lane 2, nd-lang docs/measurements/test-content-lane2-2026-12-17.md section 6). A segment
 * number, made or not (777, 5, 132, "132,"), and a name a segment has (UESEG, made by the RT LOADER and typed ueseg;
 * S3CP, one of SINTRAN III's own) print nothing. A name no segment has (ueseg before it was made, QQLOW, qqnone):
 * CR LF ILLEGAL SEGMENT NAME CR LF CR LF; inside a MODE job the job went on with its next line (M2UF:MODE).
 * sintranx fixes no segment in memory (FIX is not built), so there is nothing to undo. SINTRAN III's own segment names
 * (S3CP and the rest) are not known here, so UNFIX of one of them prints ILLEGAL SEGMENT NAME where lane 2 printed
 * nothing (BUGS.md M160). Another user than SYSTEM and no segment given were not measured and stop. */
static int run_unfix(const Fields* f, const char* text, char* why, size_t why_max) {
    char name[FIELD_MAX];
    unsigned number;
    (void)text;
    if (strcmp(mon_session()->user, "SYSTEM") != 0) return no(why, why_max, "UNFIX by another user than SYSTEM (not measured)");
    if (f->n < 1 || !field(f, 0)[0]) return no(why, why_max, "UNFIX with no segment (not measured)");
    for (int i = 1; i < f->n; i++)
        if (field(f, i)[0]) return no(why, why_max, "UNFIX with a second parameter (not measured)");
    if (octal_field(field(f, 0), &number)) return MON_COMMAND_DONE;
    size_t len = 0;
    for (const char* p = field(f, 0); *p && len + 1u < sizeof name; p++, len++)
        name[len] = (*p >= 'a' && *p <= 'z') ? (char)(*p - 'a' + 'A') : *p;
    name[len] = '\0';
    if (mon_rt_segment_named(name)) return MON_COMMAND_DONE;
    const int known = mon_segment_number_sixbit(name, len);
    if (known == MON_SEGMENT_TABLE_NOT_READ) return no(why, why_max, mon_segments_problem());
    if (known >= 0) return MON_COMMAND_DONE;
    return refuse_framed(MON_ERR_ILLEGAL_SEGMENT_NAME);
}

/* LIST-REENTRANT. ND-100 subsystems: MON lane low boot 4, lane 2, SYSTEM: BACKUP-SYSTEM and the start BACKUP gave the
 * heading and BACKUP-SYSTEM-I's line only; ZZNOSUB, a name nothing has, printed nothing of its own. ND-500 standard
 * domains are records of the same table (S3CP 044002, word 1 177777B; LIREE 043037, NDInsight 77244796
 * re/command-processor/REENTRANT-TABLE.md) and print as "ND-500 STANDARD DOMAIN:" and the name, with no numbers:
 * LIST-REENTRANT LINKAGE-LOADER on the FORTRAN500 pack gave the heading and
 * "        ND-500 STANDARD DOMAIN:    LINKAGE-LOADER" (MON lane low boot 17, 2026-12-25), and the shortened LINK the same
 * (boot 22). With no name the two kinds came mixed, in the table's order (boot 22). Not measured, each stops by
 * name: a name that fits more than one entry, and the list with no name while
 * any standard domain is defined (the order of the two kinds in the one table is the order they were made, which
 * ndmonlib does not keep across its two stores). */
static int run_list_reentrant(const Fields* f, const char* text, char* why, size_t why_max) {
    char line[96];
    MonStandardDomain d;
    char dwhy[200];
    (void)text;
    const char* want = f->n > 0 ? field(f, 0) : "";
    if (f->n > 1) return no(why, why_max, "LIST-REENTRANT with more than one parameter (not measured)");
    size_t fit = 0, dfit = 0;
    const char* domain = NULL;
    char dname[sizeof d.name];
    for (size_t i = 0;; i++) {
        const int r = mon_standard_domain_at(i, &d, dwhy, sizeof dwhy);
        if (r < 0) return no(why, why_max, dwhy);
        if (r == 0) break;
        if (!want[0]) return no(why, why_max, "LIST-REENTRANT with no name while ND-500 standard domains are defined "
                                              "(the order of the two kinds was not measured)");
        if (mon_sintran_comps(want, d.name) == 0) continue;
        dfit++;
        snprintf(dname, sizeof dname, "%s", d.name);
        domain = dname;
    }
    if (want[0]) {
        for (size_t i = 0; mon_reentrant_at(i); i++)
            if (mon_sintran_comps(want, mon_reentrant_at(i)->name) != 0) fit++;
        if (fit + dfit == 0) return MON_COMMAND_DONE;
        /* A name several subsystems fit lists them all, in the table's order, a name that is all of one of them
         * included (MON lane low boot 524, lane 2, row MLB-LREA1: UE-ME-C listed UE-MENU-C and UE-ME-C). Not measured:
         * a name two ND-500 standard domains fit, or a domain and a subsystem (their order). */
        if (dfit > 1 || (dfit > 0 && fit > 0))
            return no(why, why_max, "LIST-REENTRANT with a name more than one ND-500 standard domain, or a domain and a "
                                    "subsystem, fit (not measured)");
    }
    mon_command_put_line(NULL, "           START RESTART SEGMENT   NAME\r\n");
    if (domain != NULL) {
        snprintf(line, sizeof line, "        ND-500 STANDARD DOMAIN:    %s\r\n", domain);
        mon_command_put_line(NULL, line);
        return MON_COMMAND_DONE;
    }
    for (size_t i = 0; mon_reentrant_at(i); i++) {
        const MonReentrant* r = mon_reentrant_at(i);
        if (want[0] && mon_sintran_comps(want, r->name) == 0) continue;
        char a[16], b[16], c[16];
        snprintf(a, sizeof a, "%oB", r->start);
        snprintf(b, sizeof b, "%oB", r->restart);
        snprintf(c, sizeof c, "%oB", r->segment);
        snprintf(line, sizeof line, "%16s%8s%8s   %s\r\n", a, b, c, r->name);
        mon_command_put_line(NULL, line);
    }
    return MON_COMMAND_DONE;
}

/* ---- The list ---- */

#define PROMPT MON_DOOR_PROMPT
#define PROGRAMS (MON_DOOR_70B_ND500 | MON_DOOR_70B_ND100)


/* ---- BATCH, SET-ERROR-DEVICE, GET-ERROR-DEVICE, LIST-INITIAL-COMMANDS (SYSTEM on lane 2; nd-lang
 * docs/measurements/batch-and-initial-commands-lane2-2026-12-09.md). Who may give them is the command
 * class (PROTECTED COMMAND for others), decided before these run. ---- */

/* BATCH: an empty line, "BATCH NUMBER =      1", the prompt; the process shows on WHO-IS-ON. */
static int run_batch(const Fields* f, const char* text, char* why, size_t why_max) {
    char line[64];
    (void)text;
    if (f->n > 0) return no(why, why_max, "BATCH with a parameter");
    if (strcmp(mon_session()->user, "SYSTEM") != 0) return no(why, why_max, "BATCH by another user than SYSTEM");
    const unsigned n = mon_batch_start(why, why_max);
    if (n == 0u) return MON_COMMAND_NOT_SUPPORTED;
    snprintf(line, sizeof line, "\r\nBATCH NUMBER =%7u\r\n", n);
    mon_command_put_text(line);
    return MON_COMMAND_DONE;
}

/* SET-ERROR-DEVICE 1: an empty line, the prompt. The number is read as CLPAR reads it, decimal the default
 * (boot 760, row MLB-DDSED: 36D, 39D, 44B and 1 each gave the empty line and the prompt, and GET-ERROR-DEVICE
 * then 36, 39, 36 and 1). Which units SINTRAN takes is not built (BUGS M266): other units than 1 stop by name, as
 * do the bare form and a text CLPAR refuses. */
static int run_set_error_device(const Fields* f, const char* text, char* why, size_t why_max) {
    long n;
    (void)text;
    if (f->n != 1 || !decimal_or_d(field(f, 0), &n)) return no(why, why_max, "SET-ERROR-DEVICE with no number or not a number");
    if (n != 1) return no(why, why_max, "SET-ERROR-DEVICE of a unit other than 1 (not measured)");
    mon_error_device_set(1u);
    mon_command_put_text("\r\n");
    return MON_COMMAND_DONE;
}

/* SET-ERROR-DEVICE and GET-ERROR-DEVICE through 70B from an ND-100 program (UE-FUNC-C START gives
 * "SET-ERROR-DEVICE   37", its own terminal on sintranx). Lane 2, SYSTEM, nd-lang probe MSED
 * (docs/measurements/xmsg-200b-plan-2026-12-18.md section 10): every case back at P+1 with A D T X as loaded.
 * SET of 1 (the console, the probe's own terminal) or 37: nothing printed, GET then gives that number; SET of
 * 200 or 0: "ILLEGAL UNIT" with no CR LF and the device kept; SET X: CR LF ILLEGAL PARAMETER CR LF; SET with no
 * number asked "LOGICAL UNIT NUMBER: " (not built here). Which other numbers SINTRAN takes depends on its device
 * table and was not measured: they stop by name, except the program's own terminal (as 1 was for the probe). */
static int set_error_device_from_program(const char* params, char* why, size_t why_max) {
    Fields f;
    long n;
    memset(&f, 0, sizeof f);
    if (strcmp(mon_session()->user, "SYSTEM") != 0)
        return no(why, why_max, "SET-ERROR-DEVICE through 70B by another user than SYSTEM (not measured)");
    if (cut(params ? params : "", &f) != 0 || f.n > 1)
        return no(why, why_max, "SET-ERROR-DEVICE through 70B with more than one parameter (not measured)");
    if (f.n == 0 || f.f[0][0] == '\0')
        return no(why, why_max, "SET-ERROR-DEVICE through 70B with no number (SINTRAN asks LOGICAL UNIT NUMBER:)");
    /* The number as CLPAR reads it, decimal the default (boot 760, probe MSEE: 36, 36D, 39, 39D, 1D and 44B = 36
     * were taken). A text CLPAR refuses: X gave ILLEGAL PARAMETER (MSED); a digits-and-B text that is not octal
     * (9B, NOT OCTAL NUMBER in other commands) was not measured here. */
    if (!decimal_or_d(field(&f, 0), &n)) {
        const char* q = field(&f, 0);
        const bool digits_b = strspn(q, "0123456789") > 0 && strcmp(q + strspn(q, "0123456789"), "B") == 0;
        if (digits_b) return no(why, why_max, "SET-ERROR-DEVICE through 70B with a B number that is not octal (not measured)");
        return refuse(MON_ERR_ILLEGAL_PARAMETER);
    }
    /* ILLEGAL UNIT measured for 0, 200 and 31 (37B, MSED case 9); which units SINTRAN takes is BUGS M266 */
    if (n == 0 || n == 31 || n == 200) {
        mon_command_put_text("ILLEGAL UNIT");
        return MON_COMMAND_DONE;
    }
    if (n != 1 && n != 37 && n != (long)mon_session()->terminal_no)
        return no(why, why_max, "SET-ERROR-DEVICE through 70B of a unit whose answer was not measured");
    mon_error_device_set((uint16_t)n);
    return MON_COMMAND_DONE;
}

/* GET-ERROR-DEVICE through 70B: "ERROR DEVICE:" and the number in 7 places, no CR LF (MSED). */
static int get_error_device_from_program(const char* params, char* why, size_t why_max) {
    char line[64];
    uint16_t dev;
    Fields f;
    memset(&f, 0, sizeof f);
    if (cut(params ? params : "", &f) != 0 || f.n > 0)
        return no(why, why_max, "GET-ERROR-DEVICE through 70B with a parameter (not measured)");
    if (!mon_error_device_get(&dev))
        return no(why, why_max, "GET-ERROR-DEVICE before SET-ERROR-DEVICE (SINTRAN's own value not measured)");
    snprintf(line, sizeof line, "ERROR DEVICE:%7u", (unsigned)dev);
    mon_command_put_text(line);
    return MON_COMMAND_DONE;
}

/* GET-ERROR-DEVICE: "ERROR DEVICE:      1" with no empty line before it, the prompt. */
static int run_get_error_device(const Fields* f, const char* text, char* why, size_t why_max) {
    char line[64];
    uint16_t dev;
    (void)text;
    if (f->n > 0) return no(why, why_max, "GET-ERROR-DEVICE with a parameter");
    if (!mon_error_device_get(&dev))
        return no(why, why_max, "GET-ERROR-DEVICE before SET-ERROR-DEVICE (SINTRAN's own value not measured)");
    snprintf(line, sizeof line, "ERROR DEVICE:%7u\r\n", (unsigned)dev);
    mon_command_put_text(line);
    return MON_COMMAND_DONE;
}

/* LIST-INITIAL-COMMANDS: OUTPUT FILE: asked; to TERMINAL an empty line, the commands one a line, the
 * prompt. To a file and an empty list are not measured. */
static int run_list_initial_commands(const Fields* f, const char* text, char* why, size_t why_max) {
    const char* out = field(f, 0);
    (void)text;
    if (!output_is_terminal(out)) return no(why, why_max, "LIST-INITIAL-COMMANDS to another output than TERMINAL");
    if (mon_initial_commands_count() == 0u) return no(why, why_max, "LIST-INITIAL-COMMANDS with no initial commands");
    mon_command_put_text("\r\n");
    for (size_t i = 0; i < mon_initial_commands_count(); i++) {
        mon_command_put_text(mon_initial_commands_at(i));
        mon_command_put_text("\r\n");
    }
    return MON_COMMAND_DONE;
}

/* ---- LIST-BATCH-PROCESS, ABORT-BATCH (SYSTEM on lane 2; nd-lang
 * docs/measurements/batch-and-initial-commands-lane2-2026-12-09.md and commands-hold-files-batch-2026-12-09.md) ---- */

/* LIST-BATCH-PROCESS: an empty line, one line a process, an empty line. A parameter is passed over
 * (LIST-BATCH-PROCESS X listed the same). No question. */
static int run_list_batch_process(const Fields* f, const char* text, char* why, size_t why_max) {
    char line[64];
    (void)f; (void)text; (void)why; (void)why_max;
    mon_command_put_text("\r\n");
    for (unsigned n = 1u; n <= MON_BATCH_MAX; n++) {
        const char* user = NULL;
        if (mon_batch_active(n, &user))   /* lane 2, while BJ3 ran and from inside BJ1 */
            snprintf(line, sizeof line, "%7u ACTIVE, USER %s LOGGED IN\r\n", n, user);
        else
            snprintf(line, sizeof line, "%7u %s\r\n", n, mon_batch_running(n) ? "IDLE,    NO USER LOGGED IN" : "PASSIVE");
        mon_command_put_text(line);
    }
    mon_command_put_text("\r\n");
    return MON_COMMAND_DONE;
}

/* ABORT-BATCH n: BATCH NUMBER: asked when missing. A running (idle) process: an empty line; a passive
 * one: an empty line and " BATCH PROCESS PASSIVE"; 9: " NO SUCH BATCH"; X: the framed ILLEGAL PARAMETER.
 * Other numbers above 5, 0, and an empty answer were not measured and stop by name. */
static int run_abort_batch(const Fields* f, const char* text, char* why, size_t why_max) {
    long n;
    (void)text;
    if (f->n > 1) return no(why, why_max, "ABORT-BATCH with more than one parameter (not measured)");
    if (!field(f, 0)[0]) return no(why, why_max, "ABORT-BATCH with an empty batch number (not measured)");
    if (!decimal(field(f, 0), &n)) return refuse_framed(MON_ERR_ILLEGAL_PARAMETER);
    if (n == 9) {
        mon_command_put_text("\r\n NO SUCH BATCH\r\n");
        return MON_COMMAND_DONE;
    }
    if (n < 1 || n > MON_BATCH_MAX) return no(why, why_max, "ABORT-BATCH of this number (only 1 to 5 and 9 measured)");
    if (mon_batch_active((unsigned)n, NULL) || mon_batch_queue_count((unsigned)n) > 0u)
        return no(why, why_max, "ABORT-BATCH of a process with a job running or waiting (not measured)");
    if (mon_batch_abort((unsigned)n) != 0) {
        mon_command_put_text("\r\n BATCH PROCESS PASSIVE\r\n");
        return MON_COMMAND_DONE;
    }
    mon_command_put_text("\r\n");
    return MON_COMMAND_DONE;
}

/* ---- APPEND-BATCH, LIST-BATCH-QUEUE, DELETE-BATCH-QUEUE-ENTRY (SYSTEM on terminal 1 of lane 2; nd-lang
 * docs/measurements/batch-jobs-2026-12-09.md). The S3CP bodies (103354B, 104144B, 104322B) are not carved: the
 * forms below are the measured ones, the rest stop by name. ---- */

/* The batch number of these commands: 1 to 5 running, or the measured answers for 9 and a passive process.
 * -1 and *n set: go on; else the command's result (MON_COMMAND_DONE is 0).
 */
static int batch_number(const char* text, long* n, const char* command, char* why, size_t why_max) {
    if (strcmp(mon_session()->user, "SYSTEM") != 0)
        return no(why, why_max, "a batch command given by another user than SYSTEM (not measured)");
    if (!decimal(text, n)) return no(why, why_max, "a batch number that is no decimal number (not measured)");
    if (*n == 9) {
        mon_command_put_text("\r\n NO SUCH BATCH\r\n");   /* APPEND-BATCH 9,BJ5:BATC,BO5:SYMB */
        return MON_COMMAND_DONE;
    }
    if (*n < 1 || *n > MON_BATCH_MAX) {
        snprintf(why, why_max, "%s of batch number %ld (only 1 to 5 and 9 measured)", command, *n);
        return MON_COMMAND_NOT_SUPPORTED;
    }
    if (!mon_batch_running((unsigned)*n)) {
        if (strcmp(command, "APPEND-BATCH") == 0) {
            mon_command_put_text("\r\nBATCH PASSIVE\r\n");   /* APPEND-BATCH 2,BJ5:BATC,BO5:SYMB */
            return MON_COMMAND_DONE;
        }
        snprintf(why, why_max, "%s of a passive batch process (not measured)", command);
        return MON_COMMAND_NOT_SUPPORTED;
    }
    return -1;
}

/* APPEND-BATCH n,input,output: an empty line; the job waits on process n's queue (mon_batch.h). The three questions
 * BATCH NUMBER:, INPUT FILE:, OUTPUT FILE: when the parameters are missing. The input with its type (LOAD-MODE:BATC,
 * BJ1:BATC); the output an existing file, type SYMB when none is given (the pack's SYSTEM-OUTPUT-1 is
 * (SYSTEM)SYSTEM-OUTPUT-1:SYMB, and the boot's job was appended to it). Not built: an input file that does not exist
 * (lane 2: "WARNING, FILE DOES NOT EXIST: (SYSTEM)BJ1:BATC", the job queued, then the batch process's "Batch input
 * error" on the error device), TERMINAL as output (lane 2 wrote the job to the terminal), other users. */
static int run_append_batch(const Fields* f, const char* text, char* why, size_t why_max) {
    char path[512], err[200], shown[MON_BATCH_NAME_MAX + 40];
    long n = 0;
    (void)text;
    if (f->n > 3) return no(why, why_max, "APPEND-BATCH with more than three parameters (not measured)");
    const int r = batch_number(field(f, 0), &n, "APPEND-BATCH", why, why_max);
    if (r != -1) return r;
    const char* in = field(f, 1);
    const char* out = field(f, 2);
    if (!in[0] || !out[0]) return no(why, why_max, "APPEND-BATCH with an empty file name (not measured)");
    if (!strchr(in, ':')) return no(why, why_max, "APPEND-BATCH with an input file without its type (the default type is not measured)");
    if (in[0] == '"' || out[0] == '"') return no(why, why_max, "APPEND-BATCH with a name in quotes (not measured)");
    if (mon_file_host_path(in, "SYMB", path, sizeof path, err, sizeof err) != 0)
        return no(why, why_max, "APPEND-BATCH with an input file that does not exist: the WARNING, FILE DOES NOT EXIST "
                                "and the batch process's error on the error device are not built");
    if (output_is_terminal(out)) return no(why, why_max, "APPEND-BATCH with the output to TERMINAL (not built)");
    if (mon_file_host_path(out, "SYMB", path, sizeof path, err, sizeof err) != 0)
        return no(why, why_max, "APPEND-BATCH with an output file that does not exist (not measured)");
    /* LIST-BATCH-QUEUE shows the input as (SYSTEM)BJ2:BATC: the owner, then the name as typed, in capitals */
    int len = (in[0] == '(') ? snprintf(shown, sizeof shown, "%s", in)
                             : snprintf(shown, sizeof shown, "(%s)%s", mon_session()->user, in);
    char shown_out[MON_BATCH_NAME_MAX];
    int len_out = snprintf(shown_out, sizeof shown_out, "%s", out);
    if (len < 0 || (size_t)len >= sizeof shown || len_out < 0 || (size_t)len_out >= sizeof shown_out)
        return no(why, why_max, "APPEND-BATCH with a file name longer than the batch queue holds (not measured)");
    for (char* c = shown; *c; c++) *c = (char)toupper((unsigned char)*c);
    for (char* c = shown_out; *c; c++) *c = (char)toupper((unsigned char)*c);
    if (mon_batch_append((unsigned)n, shown, shown_out, why, why_max) != 0) return MON_COMMAND_NOT_SUPPORTED;
    mon_command_put_text("\r\n");
    return MON_COMMAND_DONE;
}

/* LIST-BATCH-QUEUE n: no empty line before; "EMPTY" when nothing waits; else one line an entry,
 * "      1  (SYSTEM)BJ2:BATC BO2:SYMB", the last one with a space after the output name (lane 2, twice, two entries;
 * why is not carved). The job running is not listed. One entry alone was not measured: which form it has is not
 * known, so it stops by name. */
static int run_list_batch_queue(const Fields* f, const char* text, char* why, size_t why_max) {
    char line[2 * MON_BATCH_NAME_MAX + 32];
    long n = 0;
    (void)text;
    if (f->n > 1) return no(why, why_max, "LIST-BATCH-QUEUE with more than one parameter (not measured)");
    const int r = batch_number(field(f, 0), &n, "LIST-BATCH-QUEUE", why, why_max);
    if (r != -1) return r;
    const size_t count = mon_batch_queue_count((unsigned)n);
    if (count == 0u) {
        mon_command_put_text("EMPTY\r\n");
        return MON_COMMAND_DONE;
    }
    if (count == 1u) return no(why, why_max, "LIST-BATCH-QUEUE with one job waiting (only two measured)");
    for (size_t i = 0; i < count; i++) {
        snprintf(line, sizeof line, "%7u  %s %s%s\r\n", (unsigned)(i + 1u), mon_batch_queue_input((unsigned)n, i),
                 mon_batch_queue_output((unsigned)n, i), i + 1u == count ? " " : "");
        mon_command_put_text(line);
    }
    return MON_COMMAND_DONE;
}

/* DELETE-BATCH-QUEUE-ENTRY n,input,output: "NO SUCH ENTRY" with no empty line before, for the names as typed in the
 * APPEND-BATCH (lane 2: BJ4:BATC,BO4:SYMB, while the queue listed (SYSTEM)BJ4:BATC BO4:SYMB). Which spelling takes an
 * entry off was not found: a name equal to a listed one stops by name. */
static int run_delete_batch_queue_entry(const Fields* f, const char* text, char* why, size_t why_max) {
    long n = 0;
    (void)text;
    if (f->n != 3) return no(why, why_max, "DELETE-BATCH-QUEUE-ENTRY without its three parameters (not measured)");
    const int r = batch_number(field(f, 0), &n, "DELETE-BATCH-QUEUE-ENTRY", why, why_max);
    if (r != -1) return r;
    for (size_t i = 0; i < mon_batch_queue_count((unsigned)n); i++) {
        if (strcasecmp(field(f, 1), mon_batch_queue_input((unsigned)n, i)) == 0)
            return no(why, why_max, "DELETE-BATCH-QUEUE-ENTRY naming the input as the queue lists it (not measured)");
    }
    mon_command_put_text("NO SUCH ENTRY\r\n");
    return MON_COMMAND_DONE;
}

/* ---- LIST-OPEN-FILES, CONNECT-FILE, CLOSE-FILE, DELETE-REENTRANT, HOLD (SYSTEM on terminal 1 of lane 2;
 * nd-lang docs/measurements/commands-hold-files-batch-2026-12-09.md) ---- */

/* A path separator of the host: '/', and on Windows also '\\'. */
static bool path_separator(char c) {
    return c == '/' || c == '\\';
}

/* The (PACK-ONE:USER)NAME:TYPE of an open file, from its host path ROOT/USER/NAME.TYPE. On Windows the part
 * after the root has backslashes (sintranx CI on windows listed "(PACK-ONE:tmp)sxrun...\\SCRATCH\\SCRATCH01:DATA;1"
 * for the scratch file), so both separators end a part. */
static void open_file_name(const OpenFileEntry* e, char* out, size_t size) {
    char user[64] = "", name[64] = "", type[16] = "";
    const char* last = NULL;
    for (const char* p = e->host_path; *p; p++) {
        if (path_separator(*p)) last = p;
    }
    const char* base = last ? last + 1 : e->host_path;
    if (last) {
        const char* u = last;
        while (u > e->host_path && !path_separator(u[-1])) u--;
        snprintf(user, sizeof user, "%.*s", (int)(last - u), u);
    }
    const char* dot = strrchr(base, '.');
    if (dot) {
        snprintf(name, sizeof name, "%.*s", (int)(dot - base), base);
        snprintf(type, sizeof type, "%.15s", dot + 1);
    } else {
        /* a SINTRAN name is at most 16 characters and a type 4, so the limits only bound what the host path holds */
        snprintf(name, sizeof name, "%.63s", base);
    }
    snprintf(out, size, "(PACK-ONE:%s)%s:%s;1", user, name, type);
}

/* LIST-OPEN-FILES: OUTPUT FILE: asked; TERMINAL, an empty answer and "LIST-OPEN-FILES,," list to the
 * terminal: an empty line, "FILE NUMBER 000101 : (PACK-ONE:SYSTEM)CF1:DATA;1" a file in number order,
 * an empty line; with no file open the two empty lines. Only the own terminal's files. The version is
 * printed ;1 as LIST-FILES does (only ;1 was measured). To a file: not measured. */
static int run_list_open_files(const Fields* f, const char* text, char* why, size_t why_max) {
    char line[160], name[128];
    const char* out = field(f, 0);
    (void)text;
    if (f->n > 1 && field(f, 1)[0]) return no(why, why_max, "LIST-OPEN-FILES with a second parameter (not measured)");
    if (out[0] && !output_is_terminal(out)) return no(why, why_max, "LIST-OPEN-FILES to another output than TERMINAL");
    mon_command_put_text("\r\n");
    for (int i = 0; i < FILE_TABLE_SIZE; i++) {
        const OpenFileEntry* e = &mon_session()->open_files[i];
        if (!e->in_use) continue;
        if (e->is_terminal || e->host_path[0] == '\0')
            return no(why, why_max, "LIST-OPEN-FILES with an open file that is not a file on the pack (not measured)");
        open_file_name(e, name, sizeof name);
        snprintf(line, sizeof line, "FILE NUMBER %06o : %s\r\n", FILE_NUMBER_MIN + i, name);
        mon_command_put_text(line);
    }
    mon_command_put_text("\r\n");
    return MON_COMMAND_DONE;
}

/* LIST-RTOPEN-FILES <output file> (LIRTO, 006-S3FS 124002B): the files RT programs hold open. Every open is
 * flagged RT or not when it is made (mon_file_table.c file_open, Ronny's answer to question 31, 2026-12-22); the
 * RT ones are listed. Measured on lane 2 as SYSTEM (nd-lang docs/measurements/ue-installer-commands-lane2-2026-12-21.md
 * sections 1, 2 and 4.5), typed and through 70B from an ND-100 program: with one file open by an RT program (PROMAN's
 * PMA-ERS-BUFFER) CR LF, "FILE NUMBER 000100 : (PACK-ONE:SYSTEM)PMA-ERS-BUFFER:DATA;1", CR LF, CR LF; with none
 * CR LF CR LF; to a file the same bytes. More than one RT file, or one file open by two RT programs, was not
 * measured and stops by name, as does an RT open that holds no record (an ND-500 extend open). */
static int run_list_rtopen_files(const Fields* f, const char* text, char* why, size_t why_max) {
    char line[160], name[128];
    const char* out = field(f, 0);
    const MonOpenFile* one = NULL;
    (void)text;
    if (f->n > 1 && field(f, 1)[0]) return no(why, why_max, "LIST-RTOPEN-FILES with a second parameter (not measured)");
    if (!out[0]) return no(why, why_max, "LIST-RTOPEN-FILES with no output file (what SINTRAN asks was not measured)");
    /* The manual (ND-60.128.5 page 182): "Permitted only for users RT and SYSTEM". The answer to another user was not
     * measured. */
    if (strcasecmp(mon_session()->user, "SYSTEM") != 0 &&
        strcasecmp(mon_session()->user, "RT") != 0)
        return no(why, why_max,
                  "LIST-RTOPEN-FILES by a user other than SYSTEM and RT (refused by the manual; "
                  "the answer "
                  "was not measured)");
    if (mon_system()->rt_opens_unlisted)
        return no(why, why_max, "LIST-RTOPEN-FILES while an RT program holds an ND-500 extend open, which has no record");
    for (const MonOpenFile* s = mon_system()->open_list; s; s = s->next) {
        if (!s->rt_opens) continue;
        if (one || s->rt_opens > 1u)
            return no(why, why_max, "LIST-RTOPEN-FILES with more than one open by RT programs (not measured)");
        one = s;
    }
    const bool to_file = out[0] && !output_is_terminal(out);
    MonCommandLines lines = {0};
    MonCommandLines* to = to_file ? &lines : NULL;
    mon_command_put_line(to, "\r\n");
    if (one) {
        OpenFileEntry e;
        memset(&e, 0, sizeof e);
        _Static_assert(sizeof e.host_path == sizeof one->rt_path, "the RT path is an entry path");
        memcpy(e.host_path, one->rt_path, sizeof e.host_path);
        open_file_name(&e, name, sizeof name);
        snprintf(line, sizeof line, "FILE NUMBER %06o : %s\r\n", (unsigned)one->rt_number, name);
        mon_command_put_line(to, line);
    }
    mon_command_put_line(to, "\r\n");
    int r = MON_COMMAND_DONE;
    if (to_file) {
        const int w = output_write(out, &lines, why, why_max);
        if (w < 0) r = MON_COMMAND_NOT_SUPPORTED;
        else if (w > 0) (void)refuse((uint32_t)w);
        free(lines.buf);
    }
    return r;
}

/* Through 70B from an ND-100 program, and 317B from one, which runs 70B's work part (mon_317B_ExecuteCommand.c): the UE
 * installer's RTCLOSE_DB, LIST-RTOPEN-FILES <file>. nd-lang probes MUE1 cases 16 and 17 (70B) and M2RO (317B,
 * lane2-commands/M2RO.cmds) on lane 2: the same bytes on the terminal or in the file, back at P+1. From an ND-500
 * program (317B there) not measured: that door is not open. */
static int list_rtopen_files_from_program(const char* params, char* why, size_t why_max) {
    Fields f;
    memset(&f, 0, sizeof f);
    if (cut(params ? params : "", &f) != 0 || f.n != 1 || field(&f, 0)[0] == '\0')
        return no(why, why_max, "LIST-RTOPEN-FILES through 70B with other than one output file: not measured");
    return run_list_rtopen_files(&f, NULL, why, why_max);
}

/* An octal number of up to six digits, an optional minus first. */
static bool octal(const char* s, long* value) {
    char* end;
    if (!s[0]) return false;
    for (const char* q = s[0] == '-' ? s + 1 : s; *q; q++) {
        if (*q < '0' || *q > '7') return false;
    }
    *value = strtol(s, &end, 8);
    return *end == '\0';
}

/* The access codes of CONNECT-FILE's letters, the codes of MON 50B (mon_file_table.h ACCESS_*). */
static int access_code(const char* letters) {
    static const struct { const char* l; int code; } t[] = {
        {"W", ACCESS_SEQ_WRITE}, {"R", ACCESS_SEQ_READ}, {"WX", ACCESS_RAND_RDWR}, {"RX", ACCESS_RAND_READ},
        {"RW", ACCESS_SEQ_RDWR}, {"WA", ACCESS_SEQ_APPEND}, {"WC", ACCESS_RAND_RDWR_CTG}, {"RC", ACCESS_RAND_READ_CTG},
    };
    for (size_t i = 0; i < sizeof t / sizeof t[0]; i++) {
        if (strcasecmp(letters, t[i].l) == 0) return t[i].code;
    }
    return -1;
}

static bool access_writes(int code) {
    return code == ACCESS_SEQ_WRITE || code == ACCESS_RAND_RDWR || code == ACCESS_SEQ_RDWR ||
           code == ACCESS_SEQ_APPEND || code == ACCESS_RAND_RDWR_CTG;
}

/* The rights CONNECT-FILE's mode needs on another user's file, and the text SINTRAN III gives when one of them is
 * missing (lane 2, qcf71, 2026-12-23): R and RX read, NOT READ ACCESS; RC read and common, NOT READ AND COMMON ACCESS;
 * W write, NOT WRITE ACCESS; WX and RW read and write, NOT READ AND WRITE ACCESS; WA write and append, NOT WRITE AND
 * APPEND ACCESS; WC read, write and common, NOT READ, WRITE AND COMMON ACCESS. */
static void connect_needs(int code, unsigned* need, uint32_t* text_code) {
    switch (code) {
    case ACCESS_SEQ_READ:
    case ACCESS_RAND_READ: *need = MON_RIGHT_R; *text_code = MON_ERR_NOT_READ_ACCESS; break;
    case ACCESS_RAND_READ_CTG: *need = MON_RIGHT_R | MON_RIGHT_C; *text_code = 0114; break;
    case ACCESS_SEQ_WRITE: *need = MON_RIGHT_W; *text_code = MON_ERR_NOT_WRITE_ACCESS; break;
    case ACCESS_RAND_RDWR:
    case ACCESS_SEQ_RDWR: *need = MON_RIGHT_R | MON_RIGHT_W; *text_code = 0113; break;
    case ACCESS_SEQ_APPEND: *need = MON_RIGHT_W | MON_RIGHT_A; *text_code = 0110; break;
    default: *need = MON_RIGHT_R | MON_RIGHT_W | MON_RIGHT_C; *text_code = 0112; break;   /* WC */
    }
}

/* CONNECT-FILE name,number,mode. Questions FILE NAME:, FILE NUMBER (OCT):, ACCESS MODE (R,W,RW,RX,WX,WA,RC,WC):.
 * Opened: nothing printed. Refusals, in the order lane 2 showed them (an empty line and the text):
 *   a mode not in the list (Q)                  ILLEGAL CHARACTER IN PARAMETER (D and DC: the same, 2026-12-02)
 *   the name not there                          NO SUCH FILE NAME
 *   the own terminal has it for write, R asked  FILE ALREADY OPENED FOR WRITE BY YOU (with numbers 0, 77, 101
 *                                               and an empty one too: before the number is looked at)
 *   the own terminal has it R, RW asked         FILE ALREADY OPEN
 *   number empty or 1                           FILE NUMBER OUT OF RANGE
 *   number another open file has                FILE NUMBER ALREADY USED
 * Other numbers outside 100B-177B, other pairs of the own opens and a name with no type stop by name. */
static int run_connect_file(const Fields* f, const char* text, char* why, size_t why_max) {
    char path[512], text2[200];
    const char* spec = field(f, 0);
    const char* num = field(f, 1);
    long n = 0;
    (void)text;
    if (f->n > 3) return no(why, why_max, "CONNECT-FILE with more than three parameters (not measured)");
    const int code = access_code(field(f, 2));
    if (code < 0) return refuse(MON_ERR_ILLEGAL_CHARACTER);
    if (!strchr(spec, ':') || spec[0] == '"') return no(why, why_max, "CONNECT-FILE with a name with no type or in quotes (not measured)");
    int r = mon_file_host_path(spec, "", path, sizeof path, text2, sizeof text2);
    if (r == MON_FILE_DELETE_STOP) return no(why, why_max, text2);
    if (r == MON_ERR_NOT_DIRECTORY_ACCESS) {
        /* Another user's file. Lane 2, SYSTEM (MON lane low and lane B, 2026-12-23, ~/laneB-keep/qcf70 and qcf71): a
         * missing one gave NO SUCH FILE NAME; otherwise the file's access word for the logged-in user decides. Each
         * mode needs a set of rights (connect_needs); when any of them is missing the refusal names the whole set
         * (WX on a W,W file: NOT READ AND WRITE ACCESS, RC on an R,R file: NOT READ AND COMMON ACCESS). With all of them
         * the file opened (R and RX on R,R; W on W,W) and LIST-OPEN-FILES named it under its owner. The files measured
         * had the same public and friend tiers, so whether SYSTEM counts as a friend there was not seen. */
        r = mon_file_host_path_read(spec, "", path, sizeof path, text2, sizeof text2);
        if (r == MON_FILE_DELETE_STOP) return no(why, why_max, text2);
        if (r == MON_ERR_NO_SUCH_FILE_NAME) return refuse(MON_ERR_NO_SUCH_FILE_NAME);
        if (r == 0 || r == MON_ERR_NOT_DIRECTORY_ACCESS) {
            const char* me = mon_config_get_current_user();
            char me_up[SINTRAN_MAX_USER + 1], rwhy[1200];
            size_t k;
            unsigned tier = 0, need = 0;
            uint32_t text_code = 0;
            for (k = 0; me && me[k] && k < SINTRAN_MAX_USER; k++) me_up[k] = (char)toupper((unsigned char)me[k]);
            me_up[k] = '\0';
            if (mon_rights_for_user(path, me_up, &tier, rwhy, sizeof rwhy) != 0) return no(why, why_max, rwhy);
            connect_needs(code, &need, &text_code);
            if ((tier & need) != need) return refuse(text_code);
            r = 0;   /* all the rights the mode needs: on to the open, as for an own file */
        }
    }
    if (r == MON_ERR_NO_SUCH_FILE_NAME) return refuse(MON_ERR_NO_SUCH_FILE_NAME);
    if (r == MON_ERR_NO_SUCH_USER_MAIN) return refuse(MON_ERR_NO_SUCH_USER_MAIN);   /* lane 2, (NOUSERX)A:DATA */
    if (r != 0) {
        /* the refusal's number in the text, so a stop says which one it is */
        char m[96];
        (void)snprintf(m, sizeof m, "CONNECT-FILE: the lookup refusal %oB, other than NO SUCH FILE NAME (not measured)",
                       (unsigned)r);
        return no(why, why_max, m);
    }
    for (int i = 0; i < FILE_TABLE_SIZE; i++) {
        const OpenFileEntry* e = &mon_session()->open_files[i];
        if (!e->in_use || strcmp(e->host_path, path) != 0) continue;
        if (access_writes(e->access_mode) && code == ACCESS_SEQ_READ) return refuse(0116);
        if (e->access_mode == ACCESS_SEQ_READ && code == ACCESS_SEQ_RDWR) return refuse(MON_ERR_FILE_ALREADY_OPEN);
        return no(why, why_max, "CONNECT-FILE of a file the terminal has open, with this pair of modes (not measured)");
    }
    if (!num[0] || strcmp(num, "1") == 0) return refuse(MON_ERR_FILE_NUMBER_RANGE);
    if (!octal(num, &n) || n < 0100 || n > 0177)
        return no(why, why_max, "CONNECT-FILE with this file number (only 100B-177B, 1 and empty measured)");
    if (mon_session()->open_files[n - FILE_NUMBER_MIN].in_use) return refuse(MON_ERR_FILE_NUMBER_IN_USE);
    r = mon_file_open_ex(spec, NULL, (uint8_t)code, (int)n);
    if (r != (int)n) {
        snprintf(text2, sizeof text2, "CONNECT-FILE: the open answered %d (a case not measured)", r);
        return no(why, why_max, text2);
    }
    return MON_COMMAND_DONE;
}

/* CONNECT-FILE through 70B from an ND-100 program (nd-lang probes MPBJ and MPBK, lane 2, SYSTEM; UE-RUN-C03 gives
 * "CONNECT-FILE (USER-ENVIRONMENT)NEW-MENU-SW:NDPF  90D RX"): nothing printed when opened, back at P+1 with D T X as
 * loaded. The file number may be decimal with a D after it: 90D opened the file as 132B (MPBK: another file asked
 * for 132 then got FILE NUMBER ALREADY USED, 133 opened). The same file with the same mode and number again gave an
 * empty line and FILE NUMBER ALREADY USED (MPBJ 04); no such file NO SUCH FILE NAME (MPBJ 05). The other answers are
 * those of the @ prompt (run_connect_file). All three parameters must be given: what SINTRAN asks a program for a
 * missing one was not measured, so that stops by name. */
static int connect_file_from_program(const char* params, char* why, size_t why_max) {
    Fields f;
    char caps[FIELD_MAX * 4];
    size_t i = 0;
    memset(&f, 0, sizeof f);
    for (const char* q = params ? params : ""; *q; q++) {
        if (i + 1u >= sizeof caps) return no(why, why_max, "CONNECT-FILE with a parameter text this long");
        caps[i++] = (char)toupper((unsigned char)*q);
    }
    caps[i] = '\0';
    if (cut(caps, &f) != 0) return no(why, why_max, "CONNECT-FILE with parameters that do not fit");
    if (f.n != 3 || !f.f[0][0] || !f.f[1][0] || !f.f[2][0])
        return no(why, why_max, "CONNECT-FILE from an ND-100 program without all three parameters (not measured)");
    {
        /* A number with D after it: only 90D (132B, MPBK) was measured; any other stops by name. */
        char* num = f.f[1];
        const size_t len = strlen(num);
        if (len > 1u && num[len - 1u] == 'D') {
            if (strcmp(num, "90D") != 0)
                return no(why, why_max, "CONNECT-FILE with a decimal file number other than 90D (not measured)");
            (void)snprintf(num, FIELD_MAX, "%o", 90u);
        }
    }
    {
        long n = 0;
        const int code = access_code(f.f[2]);
        char path[512], text2[200];
        if (code >= 0 && octal(f.f[1], &n) && n >= 0100 && n <= 0177 && strchr(f.f[0], ':') && f.f[0][0] != '"' &&
            mon_file_host_path(f.f[0], "", path, sizeof path, text2, sizeof text2) == 0) {
            const OpenFileEntry* e = &mon_session()->open_files[n - FILE_NUMBER_MIN];
            if (e->in_use && strcmp(e->host_path, path) == 0 && e->access_mode == code)
                return refuse(MON_ERR_FILE_NUMBER_IN_USE);   /* MPBJ 04 */
        }
    }
    return run_connect_file(&f, "", why, why_max);
}

/* CLOSE-FILE n: FILE NUMBER (OCT): asked (also for "CLOSE-FILE " with a blank). An open file: closed,
 * nothing printed; a number not open (101 again, 105): nothing printed; -1: every file closed, nothing
 * printed; X: an empty line and NOT OCTAL NUMBER; -1 with the scratch file 100B open and -2: below. Numbers
 * outside 100B-177B and a second parameter were not measured and stop by name. */
static int run_close_file(const Fields* f, const char* text, char* why, size_t why_max) {
    long n;
    (void)text;
    if (f->n > 1) return no(why, why_max, "CLOSE-FILE with more than one parameter (not measured)");
    if (!field(f, 0)[0]) return no(why, why_max, "CLOSE-FILE with an empty file number (not measured)");
    if (!octal(field(f, 0), &n)) return refuse(024);   /* NOT OCTAL NUMBER */
    if (n == -1) {
        /* With the scratch file 100B open (the application lane, lane 2, WSL ~/app-keep/spt): 100B and a file
         * SET-PERMANENT-OPEN marked stay open, nothing printed; the files of a running MODE job stay too
         * (program-exit-open-files-2026-12-09.md). mon_file_table_close_all_but_scratch is that rule. */
        if (mon_session()->open_files[0].in_use) {
            mon_file_table_close_all_but_scratch(NULL);
            return MON_COMMAND_DONE;
        }
        for (int i = 0; i < FILE_TABLE_SIZE; i++) {
            if (mon_session()->open_files[i].in_use) (void)mon_file_close(FILE_NUMBER_MIN + i);
        }
        return MON_COMMAND_DONE;
    }
    if (n == -2) {
        /* spt: every file closed, the scratch file 100B and the marked file too; LIST-OPEN-FILES then lists
         * nothing. The same close as 43B -2. */
        mon_file_table_close_all_for_exit(NULL);
        return MON_COMMAND_DONE;
    }
    if (n < 0100 || n > 0177) return no(why, why_max, "CLOSE-FILE of a number outside 100B-177B (not measured)");
    if (mon_session()->open_files[n - FILE_NUMBER_MIN].in_use && mon_file_close((int)n) != 0)
        return no(why, why_max, "CLOSE-FILE: the close failed");
    return MON_COMMAND_DONE;
}

/* SET-PERMANENT-OPEN n typed at the prompt, as SYSTEM on terminal 1 (the application lane, lane 2, WSL
 * ~/app-keep/spt). An open file (101 after OPEN-FILE PO1:DATA,RW): nothing printed, back at @, and the file is
 * marked: the end of a program and CLOSE-FILE -1 leave it open, CLOSE-FILE -2 closes it (mon_file_table_set_permanent,
 * the routine of MON 236B). A number no file is open under (150, 150B, 66D): NO FILE OPEN WITH THIS NUMBER. No
 * number: FILE NUMBER (OCT): asked; an empty answer: back at @, nothing printed. Stopped by name, not measured: a
 * number written with B or D for a file that is open (66D and 102B were typed only after 102 had closed), the
 * scratch file 100B, a number outside 100B-177B, text that is not a number, and more than one parameter. */
static int run_set_permanent_open(const Fields* f, const char* text, char* why, size_t why_max) {
    char num[FIELD_MAX];
    long n = 0;
    bool suffix = false;
    (void)text;
    if (f->n > 1) return no(why, why_max, "SET-PERMANENT-OPEN with more than one parameter (not measured)");
    if (!field(f, 0)[0]) return MON_COMMAND_DONE;   /* spt: an empty answer, back at @ */
    (void)snprintf(num, sizeof num, "%s", field(f, 0));
    {
        const size_t len = strlen(num);
        const char last = len > 1u ? num[len - 1u] : '\0';
        if (last == 'B' || last == 'D') {
            num[len - 1u] = '\0';
            suffix = true;
            if (last == 'D') {
                for (const char* q = num; *q; q++) {
                    if (*q < '0' || *q > '9')
                        return no(why, why_max, "SET-PERMANENT-OPEN with a number that is not a number (not measured)");
                }
                n = strtol(num, NULL, 10);
            } else if (!octal(num, &n)) {
                return no(why, why_max, "SET-PERMANENT-OPEN with a number that is not a number (not measured)");
            }
        } else if (!octal(num, &n)) {
            return no(why, why_max, "SET-PERMANENT-OPEN with a number that is not octal (not measured)");
        }
    }
    if (n < 0100 || n > 0177) return no(why, why_max, "SET-PERMANENT-OPEN of a number outside 100B-177B (not measured)");
    if (!mon_session()->open_files[n - FILE_NUMBER_MIN].in_use) return refuse(0132);   /* NO FILE OPEN WITH THIS NUMBER */
    if (n == 0100) return no(why, why_max, "SET-PERMANENT-OPEN of the scratch file 100B (not measured)");
    if (suffix)
        return no(why, why_max, "SET-PERMANENT-OPEN of an open file with the number written with B or D (not measured)");
    if (mon_file_table_set_permanent((int)n) != 0)
        return no(why, why_max, "SET-PERMANENT-OPEN of a file that cannot be marked (a terminal; not measured)");
    return MON_COMMAND_DONE;   /* spt: nothing printed */
}

/* DELETE-REENTRANT name: NAME: asked; a name not in the list: "NO SUCH NAME" with no empty line before
 * it. A name in the list (lane 2 printed NO SCRATCH FILE OPENED WITH FILE NO. 100 and SEGMENT NUMBER
 * 130B IS NOT CLEARED for BACKUP-SYSTEM-I after CLOSE-FILE 100, and kept nothing) is not modelled. */
static int run_delete_reentrant(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)text;
    if (f->n > 1) return no(why, why_max, "DELETE-REENTRANT with more than one parameter (not measured)");
    if (!field(f, 0)[0]) return no(why, why_max, "DELETE-REENTRANT with an empty name (not measured)");
    for (size_t i = 0; mon_reentrant_at(i); i++) {
        if (strcmp(mon_reentrant_at(i)->name, field(f, 0)) == 0) {
            /* lane 2 (nd-lang docs/measurements/reentrant-other-user-define-lane2-2026-12-13.md): DELETE-REENTRANT
             * LIST-SYSTEMS printed nothing and took every name on its segment and the segment name off
             * (mon_reentrant_delete) */
            if (mon_reentrant_delete(field(f, 0), why, why_max) != 0) return MON_COMMAND_NOT_SUPPORTED;
            return MON_COMMAND_DONE;
        }
        if (strcasecmp(mon_reentrant_at(i)->name, field(f, 0)) == 0)
            return no(why, why_max, "DELETE-REENTRANT of a subsystem in the list in other letters (not measured)");
    }
    mon_command_put_text("NO SUCH NAME\r\n");
    return MON_COMMAND_DONE;
}

/* HOLD count,unit, measured by SYSTEM on terminal 1 of lane 2 (nd-lang docs/measurements/hold-2026-12-09.md and
 * commands-hold-files-batch-2026-12-09.md). NO. OF UNITS: and TIME UNIT: asked. X,2, ,2 and 2X,2: the framed
 * ILLEGAL PARAMETER. A count of 0 with any unit (0,2, 0,4, 0,0): an empty line at once. Otherwise an empty line,
 * then the wait: 3,2 three seconds, 100,1 two, 1,3 a minute (DATCL before and after); the S3CP command body
 * (L07 carve 052017B) calls MON 104B with the two parameters read, so the units are 104B's (mon_clock_hold_ms).
 * A third parameter (1,2,X and 1,2,) is not read; "2 2" is 2,2; 1B was taken (a B suffix: octal, only 1B
 * measured). An ESCAPE ends the wait (40,2, 1,4, 40000,2, 65535,1 and -1,2): mon_command_wait_end. The host makes
 * the wait (MON_COMMAND_WAIT). Not modelled, each a stop by name: unit 0 or above 4 with a count above 0 (the
 * run-time error ERROR 12 ILLEGAL TIME PARAMETER and its error-device report; "2," is unit 0), a negative count
 * (-1,2 did not come back within 8 s; how long it waits is not known) and a count above 32767 (how long 40000,2
 * and 65535,1 wait is not known). In a MODE job and a batch job: the same texts and waits (3,2 three seconds). */
static long long s_hold_ms;   /* run_hold -> go_on: the wait of MON_COMMAND_WAIT */
/* Which command's wait is running, for mon_command_wait_end: HOLD (the wait ends the command) or a TERMINAL-STATUS
 * interval (the list again and the next wait, until an ESCAPE). */
enum { WAIT_HOLD = 0, WAIT_TERMINAL_STATUS = 1 };
static int s_wait_kind = WAIT_HOLD;
static char s_ts_terminal[FIELD_MAX]; /* the terminal number of the interval's list, "" for every terminal */

static bool hold_number(const char* s, long* value) {
    const size_t n = strlen(s);
    if (n >= 2u && s[n - 1] == 'B') {
        char digits[FIELD_MAX];
        snprintf(digits, sizeof digits, "%.*s", (int)(n - 1), s);
        return digits[0] != '-' && octal(digits, value);
    }
    return decimal(s, value);
}

static int run_hold(const Fields* f, const char* text, char* why, size_t why_max) {
    long count, unit;
    (void)text;
    const size_t cn = strlen(field(f, 0));
    if (cn >= 2u && field(f, 0)[cn - 1] == 'B' && hold_number(field(f, 0), &count) && count != 1)
        return no(why, why_max, "HOLD with an octal count other than 1B (not measured)");
    if (!hold_number(field(f, 0), &count)) return refuse_framed(MON_ERR_ILLEGAL_PARAMETER);
    if (count == 0) {
        mon_command_put_text("\r\n");
        return MON_COMMAND_DONE;
    }
    if (count < 0) return no(why, why_max, "HOLD with a negative count (how long it waits is not known)");
    if (count > 32767) return no(why, why_max, "HOLD with a count above 32767 (how long it waits was not measured)");
    if (!field(f, 1)[0]) unit = 0;
    else if (!decimal(field(f, 1), &unit)) return refuse_framed(MON_ERR_ILLEGAL_PARAMETER);
    if (unit < 1 || unit > 4) return no(why, why_max, "HOLD with time unit 0 or above 4 (a run-time error, not modelled)");
    mon_command_put_text("\r\n");
    s_wait_kind = WAIT_HOLD;
    s_hold_ms = mon_clock_hold_ms((int32_t)count, (int32_t)unit);
    /* SINTRAN's HOLD command waits in MON 104B (L07 carve 052017B), which puts the RT description in the time queue:
     * lane 2 read BCH01's word 0 (TLNK) 177777B during a batch job's @HOLD 120,2 (nd-lang probe MTS3T, section 5.21),
     * and TERMINAL-STATUS showed HOLD. The host carries out the wait (MON_COMMAND_WAIT); a batch job's session is put
     * in ndmonlib's time queue for it, so that TERMINAL-STATUS sees it, and taken out at its next line or the job's
     * end. A terminal's HOLD is not put in: an ESCAPE ends it in the host, outside ndmonlib. */
    MonSession *held = mon_session();
    if (held != NULL && mon_batch_of_session(held) != 0u)
        mon_timeq_hold_begin(held, NULL, (s_hold_ms + MON_CLOCK_SLICE_MS - 1) / MON_CLOCK_SLICE_MS);
    return MON_COMMAND_WAIT;
}

/* TERMINAL-STATUS <terminal number>,<interval> through 70B from an ND-100 program (INSTALL-FH-C01 gives
 * "TERM-STAT,,,,"). Lane 2, SYSTEM at terminal 1 (nd-lang probe MPEB, docs/measurements/lane-b-round12-2026-12-14.md
 * section 2), each back at P+1 with D T X as loaded:
 *   CR LF, " LOG.NO  USER            MODE    CPU-MIN OUT OF  LAST COMMAND", CR LF, then a row per active terminal
 *   in the order of the terminal numbers, each ending CR LF:
 *   "      1 SYSTEM           COMMAND      0     0  TERM-STAT,,,," and
 *   "    670 SYSTEM           HOLD         0     0  (SYSTEM)ND-500-MON-J".
 * TERM-STAT 1,,, gave the header and the row of 1, TERM-STAT 670,,, the row of 670, TERM-STAT 46,,, (a terminal
 * nobody uses) the header alone. The number is decimal (ND-60.128.5 @TERMINAL-STATUS; terminal-numbers-2026-12-02.md
 * section 6). The row: the number in 7 places, a space, the user in 16, the mode text as S3CP keeps it (" COMMAND",
 * " HOLD   ", " USER   ", " RTWT   " at 114614B to 114637B, L07 carve), CPU minutes in 7 places, minutes logged on
 * (OUT OF) in 6, two spaces, the last command's first 20 characters. The own row's mode is COMMAND, since the 70B is
 * running a command; its last command is the 70B line (MonSession.last_command).
 * Another terminal logged in at @ (nd-lang probe TSTA with command file TST2, SYSTEM at terminal 39 that had typed
 * WHO-IS-ON, docs/measurements/test-system-layout-2026-12-13.md round 28): its row in the same layout after the own
 * one, mode COMMAND, CPU-MIN and OUT OF 0, LAST COMMAND the line it typed (MonSession.last_command, set at @ too).
 * Built for what was measured: CPU-MIN and OUT OF in whole minutes rounded down (nd-lang probe MTS1 d), another
 * terminal at @ whose last line was a command or an answer (MTS1 c: the answer), another terminal whose program
 * waits for its terminal's input (MTS1 a: USER) or is inside a 104B HOLD (lane B (D) b: HOLD), and the header alone for a known terminal nobody is logged in at.
 * Still stopped by name: another terminal's program in any other state, a batch process running, a batch process of
 * a minute or more of CPU, an interval other than empty (periodic output), other parameters. */
/* One row of TERMINAL-STATUS (the layout in the comment above): 0, or MON_COMMAND_NOT_SUPPORTED with why for what
 * was not measured. own: the session served, whose mode is COMMAND since the 70B runs a command. */
static int terminal_status_row(const MonSession *s, bool own, char *row, size_t row_max, char *why,
                               size_t why_max)
{
    uint64_t units = 0;
    uint32_t on = 0;
    const unsigned batch = own ? 0u : mon_batch_of_session(s);
    if (batch != 0u && mon_batch_active(batch, NULL))
    {
        /* A job in @HOLD is in the time queue (run_hold): WLINK 0, TLNK not 0, " HOLD" (lane 2 MTS3T, section 5.21:
         * "    670 SYSTEM           HOLD         0     0  HOLD 120,2"). A job running a program (lane 2 MTS5T: USER) or
         * between its lines: running and other waits are not told apart, so that stops by name. */
        if (mon_timeq_hold_left(s) <= 0)
        {
            /* A job running a program that is not inside a call that waits: USER, as for a terminal (lane 2, MON lane
             * low 2026-12-22, WSL ~/laneB-keep/qtsb/run1: PMBRN, a CPU loop, in TSL:BATC showed
             * "    670 SYSTEM           USER         0     0  TIME-USED", twice 20 s apart). Its OUT OF was 0 there;
             * other minutes, a program in a wait and a job between its lines were not measured. */
            uint64_t ju = 0;
            uint32_t jmin = 0;
            if (!s->program.loaded ||
                (s->mon_call_waits && s->mon_call_waits_number != 0122u))
                return no(why, why_max,
                          "TERMINAL-STATUS through 70B with a batch process running a job that is not "
                          "in @HOLD and not running a program outside a wait: its mode "
                          "(USER or RTWT) is not told apart");
            for (int cpu = MON_CPU_ND100; cpu <= MON_CPU_ND500; cpu++)
            {
                uint64_t u = 0;
                if (mon_cpu_time_units(s, (MonCpuKind)cpu, false, &u) != 0)
                    return no(why, why_max,
                              "TERMINAL-STATUS through 70B: the host gives no instructions-a-second of "
                              "this machine's CPU");
                ju += u;
            }
            if (mon_batch_out_of(batch, &jmin) == 1 && jmin != 0u)
                return no(why, why_max,
                          "TERMINAL-STATUS through 70B with a batch job running a program of a minute or more "
                          "of log-on time: not measured");
            (void)snprintf(row, row_max, "%7u %-16.16s USER   %7u%6u  %.20s\r\n",
                           (unsigned)s->terminal_no, s->user, (unsigned)(ju / 3000u), 0u, s->last_command);
            return 0;
        }
        uint64_t bu = 0;
        uint32_t bmin = 0;
        for (int cpu = MON_CPU_ND100; cpu <= MON_CPU_ND500; cpu++)
        {
            uint64_t u = 0;
            if (mon_cpu_time_units(s, (MonCpuKind)cpu, false, &u) != 0)
                return no(why, why_max,
                          "TERMINAL-STATUS through 70B: the host gives no instructions-a-second of "
                          "this machine's CPU");
            bu += u;
        }
        /* CPU-MIN: TERMS divides every row's CPU time by 9TIM2 (see below); 9TIM2 read on lane 2: 3000. OUT OF of a
         * held job was measured only as 0 (MTS3T), so a job with log-on minutes still stops. */
        if (mon_batch_out_of(batch, &bmin) == 1 && bmin != 0u)
            return no(why, why_max,
                      "TERMINAL-STATUS through 70B with a batch job in @HOLD of a minute or more "
                      "of log-on time: not measured");
        (void)snprintf(row, row_max, "%7u %-16.16s HOLD   %7u%6u  %.20s\r\n",
                       (unsigned)s->terminal_no, s->user, (unsigned)(bu / 3000u), 0u, s->last_command);
        return 0;
    }
    /* The MODE text (TERMS, L07 S3CP 115100B-115117B): the RT description's word 13B (WLINK) not 0 gives " USER" when
     * the terminal's word 22B is 2, else " COMMAND"; WLINK 0 gives " HOLD" when word 0 (TLNK) is not 0, else " RTWT"
     * (JAF jumps when A is not 0; lane 2 section 5.21: batch process 1 in @HOLD had word 0 177777B, word 13B 0, HOLD).
     * Lane 2 (nd-lang probe MTS1 a, ue-installer-commands-lane2-2026-12-21.md section 5.17): terminal 39 inside
     * FMAC-1408D, waiting at IMAGE-FILE, showed USER and FMAC-1408D. What stores 2 in word 22B was not read, and
     * ndmonlib keeps no WLINK of a background program: only a program waiting for its terminal's input is built. */
    const char *mode = "COMMAND";
    if (!own && s->program.loaded)
    {
        /* A program inside a 104B HOLD is in the time queue (mon_timeq_hold_begin) and not in the execution
         * queue: WLINK 0, TLNK not 0, " HOLD". Lane B (D) b, 2026-12-22: terminal 39 in PMHLD's MON 104 HOLD
         * showed HOLD, word 0 014465B, word 13B 0. A program in a CPU loop showed USER (lane B (D) a, word 13B
         * 030505B). A program inside another monitor call that waits (135B, 122B, XMSG, a full output
         * buffer) is marked (MonSession.mon_call_waits, Ronny's answer to question 30): what such a wait
         * shows was not measured, so it stops by name; a program not in a wait is running: USER. Lane B
         * (2026-12-22, probe PQWB on terminal 39, ~/laneB-keep/q30): a program waiting in 122B
         * ReserveResource for its terminal's input part showed "39 SYSTEM USER 0 4 PQWB": USER. */
        if (s->tin_reader_waits)
            mode = "USER   ";
        else if (mon_timeq_hold_left(s) > 0)
            mode = "HOLD   ";
        else if (s->mon_call_waits && s->mon_call_waits_number == 0122u)
            mode = "USER   ";
        else if (s->mon_call_waits)
            return no(
                why, why_max,
                "TERMINAL-STATUS through 70B with another terminal's program inside a monitor "
                "call that waits (not measured)");
        else
            mode = "USER   ";
    }
    for (int cpu = MON_CPU_ND100; cpu <= MON_CPU_ND500; cpu++)
    {
        uint64_t u = 0;
        if (mon_cpu_time_units(s, (MonCpuKind)cpu, false, &u) != 0)
            return no(
                why, why_max,
                "TERMINAL-STATUS through 70B: the host gives no instructions-a-second of this "
                "machine's CPU");
        units += u;
    }
    if (batch != 0u)
    {
        /* An idle batch process (TERMS, L07 S3CP; NDInsight command-processor/TERMINAL-STATUS-ROW.md): CPU-MIN,
         * then the process's INLOG word: 0 prints OUT OF 0 and ends the row (115153B-115155B; lane 2 TSB5 to
         * TSB8, "    672 SYSTEM           COMMAND      0     0"); not 0 prints OUT OF = (now - TIMON) / 9TIM2
         * (120743B-120751B, 115156B-115161B), two blanks (020040B at 115260B) and the last command, empty for an
         * idle process (lane 2 TSB4 and round 29, "    670 SYSTEM           COMMAND      0     1  "). CPU-MIN
         * divided by 9TIM2 as for a terminal (115121B-115136B), 9TIM2 read on lane 2: 3000. */
        uint32_t minutes = 0;
        if (mon_batch_out_of(batch, &minutes) == 0)
            (void)snprintf(row, row_max, "%7u %-16.16s COMMAND%7u%6u\r\n", (unsigned)s->terminal_no,
                           s->user, (unsigned)(units / 3000u), 0u);
        else
            (void)snprintf(row, row_max, "%7u %-16.16s COMMAND%7u%6u  \r\n",
                           (unsigned)s->terminal_no, s->user, (unsigned)(units / 3000u), (unsigned)minutes);
        return 0;
    }
    if (own)
        on = mon_clock_logged_on_seconds();
    else if (mon_clock_session_logged_on_seconds(s, &on) != 0)
        return no(why, why_max,
                  "TERMINAL-STATUS through 70B: another terminal's log-on time is not known");
    /* CPU-MIN and OUT OF: whole minutes, rounded down. TERMS divides with RDIV by 9TIM2 (115126B-115135B,
     * 115156B-115161B; NDInsight command-processor/TERMINAL-STATUS-ROW.md). 9TIM2 (004122B) read on lane 2
     * 2026-12-22 through the monitor's data page table: 3000 (MON lane low, run qtim2). Lane 2 also
     * counted one a minute (MTS1 d: 2 min 2 s of CPU printed 2, 3 min 21 s logged on printed 3). 3000 basic time
     * units of 20 ms are a minute. */
    (void)snprintf(row, row_max, "%7u %-16.16s %s%7u%6u  %.20s\r\n", (unsigned)s->terminal_no,
                   s->user, mode, (unsigned)(units / 3000u), (unsigned)(on / 60u), s->last_command);
    return 0;
}

static int terminal_status_from_program(const char* params, char* why, size_t why_max) {
    static const char head[] = "\r\n LOG.NO  USER            MODE    CPU-MIN OUT OF  LAST COMMAND\r\n";
    Fields f;
    memset(&f, 0, sizeof f);
    if (cut(params ? params : "", &f) != 0)
        return no(why, why_max, "TERMINAL-STATUS through 70B: a line this long");
    for (int i = 1; i < f.n; i++)
        if (f.f[i][0] != '\0')
            return no(why, why_max, "TERMINAL-STATUS through 70B with an interval or more parameters: not measured");
    long want = -1; /* -1: every active terminal */
    const char* t = f.n > 0 ? f.f[0] : "";
    if (t[0] != '\0') {
        char* end = NULL;
        if (strspn(t, "0123456789") != strlen(t))
            return no(why, why_max, "TERMINAL-STATUS through 70B with a terminal number not decimal digits: not "
                                    "measured");
        want = strtol(t, &end, 10);
        if (want < 0 || want > 65535) return no(why, why_max, "TERMINAL-STATUS through 70B: a number this large");
    }
    const MonSystem *sys = mon_system();
    /* A batch process gets its row from terminal_status_row: idle, from the carve and lane 2; running a job
     * (lane 2: 670 as HOLD with (SYSTEM)ND-500-MON-J, TSTA), stopped by name there. */
    const MonSession* me = mon_session();
    /* the rows in the order of the terminal numbers (MPEB, TST2): the sessions taken lowest number first; pass 0
     * checks every row (a stop prints nothing), pass 1 prints */
    char row[96];
    bool any = false;
    for (int pass = 0; pass < 2; pass++)
    {
        if (pass == 1)
        {
            if (!any && want >= 0)
            {
                bool known = false;
                for (size_t i = 0; i < sys->terminal_count; i++)
                    if ((long)sys->terminals[i] == want)
                        known = true;
                if (!known)
                    return no(why, why_max,
                              "TERMINAL-STATUS through 70B with a number that is not a terminal: "
                              "not measured");
            }
            mon_command_put_text(head);
        }
        bool first = true;
        uint32_t after = 0;
        for (;;)
        {
            const MonSession *next = NULL;
            for (const MonSession *o = sys->sessions; o; o = o->next)
            {
                if (!o->logged_in || o->ended)
                    continue;
                if (want >= 0 && (long)o->terminal_no != want)
                    continue;
                if (!first && o->terminal_no <= after)
                    continue;
                if (next == NULL || o->terminal_no < next->terminal_no)
                    next = o;
            }
            if (next == NULL)
                break;
            first = false;
            after = next->terminal_no;
            const int r = terminal_status_row(next, next == me, row, sizeof row, why, why_max);
            if (r != 0)
                return r;
            any = true;
            if (pass == 1)
                mon_command_put_text(row);
        }
    }
    return MON_COMMAND_DONE;
}

/* TERMINAL-STATUS typed at the @ prompt (MHR15, MON lane low's boot 185, lane 2, SYSTEM at terminal 1, WSL
 * ~/mlow-keep/b185-transcript.txt lines 125-191): TERMINAL NUMBER: and INTERVAL(SEC.): asked when missing; the header
 * and rows of the 70B form, then one more CR LF before the @; X gave CR LF ILLEGAL PARAMETER CR LF and that CR LF. An
 * interval lists again every so many seconds until ESCAPE (",5": three lists in 12 s, then the @ with no text):
 * measured, not built (no periodic output here), it stops by name. */
static int run_terminal_status(const Fields* f, const char* text, char* why, size_t why_max)
{
    (void)text;
    if (f->n > 2)
        return no(why, why_max, "TERMINAL-STATUS at the prompt with more than two parameters: not measured");
    const char* t = field(f, 0);
    if (strspn(t, "0123456789") != strlen(t))
        return refuse_framed(MON_ERR_ILLEGAL_PARAMETER);
    if (field(f, 1)[0] != '\0')
    {
        /* the interval (boot 185, ",5"): the list (the header and the rows), then MON_COMMAND_WAIT of that many
         * seconds; mon_command_wait_end lists again and waits again until an ESCAPE. Only 5 was measured; another
         * number of seconds is the same wait. Not measured, each a stop by name: an interval that is not decimal
         * digits, 0, one above 32767, and an interval inside a MODE job. */
        long sec = 0;
        if (strspn(field(f, 1), "0123456789") != strlen(field(f, 1)) || !decimal(field(f, 1), &sec))
            return no(why, why_max, "TERMINAL-STATUS with an interval that is not decimal digits: not measured");
        if (sec < 1 || sec > 32767)
            return no(why, why_max, "TERMINAL-STATUS with an interval of 0 or above 32767 seconds: not measured");
        if (mon_mode_running())
            return no(why, why_max, "TERMINAL-STATUS with an interval in a MODE job: not measured");
        const int lr = terminal_status_from_program(t, why, why_max);
        if (lr != MON_COMMAND_DONE)
            return lr;
        (void)snprintf(s_ts_terminal, sizeof s_ts_terminal, "%s", t);
        s_wait_kind = WAIT_TERMINAL_STATUS;
        s_hold_ms = (long long)sec * 1000LL;
        return MON_COMMAND_WAIT;
    }
    const int r = terminal_status_from_program(t, why, why_max);
    if (r == MON_COMMAND_DONE)
        mon_command_put_text("\r\n");
    return r;
}

/* HOLD through 70B from an ND-100 program (BACKGAMMON gives HOLD 1,1). Lane 2, SYSTEM, a background program
 * (nd-lang probe MPAF cases 2 and 3, docs/measurements/round22-lane2-2026-12-13.md section 1): HOLD 1,1 and
 * HOLD 2,2 printed nothing (the @ prompt prints an empty line first) and came back at P+1 with A D T X as
 * loaded. The wait is the command body's MON 104B with the two numbers (L07 carve 052017B, as at the @ prompt);
 * how long it lasted was not timed in that probe. The program waits in the call (mon_command_line_nd100).
 * Only decimal counts 1 to 32767 with units 1 to 4 are taken, and a count of 0 with unit 2 (M317H, below); another
 * count of 0, an octal or negative count, a third parameter and a unit out of range were not measured from a
 * program and stop by name. */
static int hold_from_program(const char* params, char* why, size_t why_max) {
    Fields f;
    memset(&f, 0, sizeof f);
    long count, unit;
    if (cut(params ? params : "", &f) != 0 || f.n > 2)
        return no(why, why_max, "HOLD through 70B with more than two parameters (not measured)");
    /* A parameter left out is asked for at the terminal, as at the @ prompt: lane 2, SYSTEM on terminal 1, a
     * background program (nd-lang probe MPAP, docs/measurements/round24-lane2-2026-12-13.md): HOLD 1 asked
     * "TIME UNIT: ", HOLD alone "NO. OF UNITS: " and then "TIME UNIT: ", each answer typed and RETURN, then the
     * wait, nothing more printed, back at P+1 with A D T X as loaded. The asking and reading:
     * mon_command_line_nd100 (mon_command.c). */
    if (f.n < 2) {
        snprintf(why, why_max, "%s", f.n == 0 ? "NO. OF UNITS: " : "TIME UNIT: ");
        return MON_COMMAND_ASK;
    }
    if (!decimal(field(&f, 0), &count) || !decimal(field(&f, 1), &unit))
        return no(why, why_max, "HOLD through 70B with a parameter that is not a decimal number (not measured)");
    /* HOLD 0,2 through 317B (nd-lang probe M317H, MON lane low's boot 33, lane 2, SYSTEM; WSL
     * ~/mlow-keep/b33-emulator.err): the command body passed 0 and 2 to its MON 104B unchanged (L07 S3CP 052017B-
     * 052025B, no range test in the body or in the parameter reader's common part 035723B-035777B), 104B came back
     * at P+1, then 317B at P+1 with A D T X as loaded, nothing printed, 1 basic time unit gone. Only unit 2 was
     * measured with a count of 0; other units stop by name below. */
    if (count == 0 && unit == 2) return MON_COMMAND_DONE;
    if (count < 1 || count > 32767)
        return no(why, why_max, "HOLD through 70B with a count outside 1 to 32767 (not measured)");
    if (unit < 1 || unit > 4) return no(why, why_max, "HOLD through 70B with time unit 0 or above 4 (not measured)");
    s_hold_ms = mon_clock_hold_ms((int32_t)count, (int32_t)unit);
    return MON_COMMAND_WAIT;
}

/* PRLS device,part through 70B from an ND-100 program (PO-STOP-D02 gives PRLS 2240B 1). PRLS is the S3CP command
 * record 30 of 3COMT (mon_s3cp_cmdtable_gen.c: parameter descriptor 060267B, MON 125B ForceRelease). Lane 2, SYSTEM on
 * terminal 1, a background program (nd-lang probe MPAS, docs/measurements/round24-lane2-2026-12-13.md): PRLS 2240B 1
 * printed nothing and came back at P+1 with A D T X as loaded; nothing held device 2240B there. Built for a part that
 * nothing holds: nothing done, nothing printed. A part that is held (what ForceRelease then does to its holder), other
 * than two parameters, and a number with no B suffix above 7 (octal or decimal not known) were not measured: each stops
 * by name. */
static bool prls_number(const char* s, long* value) {
    const size_t n = strlen(s);
    if (n >= 2u && s[n - 1] == 'B') {
        char digits[FIELD_MAX];
        snprintf(digits, sizeof digits, "%.*s", (int)(n - 1), s);
        return digits[0] != '-' && octal(digits, value);
    }
    return decimal(s, value) && *value >= 0 && *value <= 7;   /* the same in octal and decimal */
}

static int prls_from_program(const char* params, char* why, size_t why_max) {
    Fields f;
    memset(&f, 0, sizeof f);
    long device, part;
    /* PO-STOP-D02 0 gives the text PRLS 2240B 1, CR LF, a 0 byte, more bytes: on lane 2 it printed nothing and the
     * program ended at @ (nd-lang lane2-commands/DP2.cmds, round 25 of test-system-layout-2026-12-13.md), so the CR
     * ends the parameters. Measured for PRLS only. */
    char line[FIELD_MAX * 2];
    snprintf(line, sizeof line, "%s", params ? params : "");
    line[strcspn(line, "\r")] = '\0';
    if (cut(line, &f) != 0 || f.n != 2)
        return no(why, why_max, "PRLS through 70B with other than two parameters (not measured)");
    if (!prls_number(field(&f, 0), &device) || !prls_number(field(&f, 1), &part) || device > 0177777 || part > 1)
        return no(why, why_max, "PRLS through 70B with a parameter not measured (an octal number with B, or 0 to 7)");
    if (mon_is_device_reserved((uint32_t)device, (uint8_t)part))
        return no(why, why_max, "PRLS through 70B of a part that is reserved (not measured)");
    return MON_COMMAND_DONE;
}

/* UE-AUTOMATIC-LOGIN through 70B (L07 S3CP 115537B, command table row 239). The questions are ALL TERMINALS ? (Y or
 * N), ENABLE=1/DISABLE=0: and, after N, TERMINAL NUMBER: (nd-lang lane B section 5.25, 2026-12-22). The carve sets or
 * clears one bit in each terminal's datafield word 25B and in a second table entry, then saves the segment (MON
 * 164B). Lane 2: Y 0 and N 0 n leave the log-in as it is (the greeting and ENTER); Y 1 and N 1 n make the next
 * log-in at that terminal go into user USER-ENVIRONMENT. ndmonlib never logs in into UE by itself, so turning it
 * off for all terminals (the UE installer's Y 0, probe MUAL: nothing printed, P+1) leaves nothing to change. Turning
 * it on, one terminal, and the other forms were not built and stop by name. */
/* The one check both doors share: two fields, Y and 0, is built; anything else stops by name. */
static int ue_automatic_login_off(const Fields *f, const char *door, char *why, size_t why_max)
{
    if (f->n != 2)
    {
        (void)snprintf(why, why_max, "UE-AUTOMATIC-LOGIN %s with other than two parameters (one terminal) is not built",
                       door);
        return MON_COMMAND_NOT_SUPPORTED;
    }
    if (strcasecmp(field(f, 0), "Y") != 0 || strcmp(field(f, 1), "0") != 0)
    {
        (void)snprintf(why, why_max,
                       "UE-AUTOMATIC-LOGIN %s: only Y 0 (all terminals, off) is built; turning the log-in into UE on is "
                       "not carried out",
                       door);
        return MON_COMMAND_NOT_SUPPORTED;
    }
    return MON_COMMAND_DONE;
}

static int ue_automatic_login_from_program(const char *params, char *why, size_t why_max)
{
    Fields f;
    memset(&f, 0, sizeof f);
    if (cut(params ? params : "", &f) != 0)
        return no(why, why_max, "UE-AUTOMATIC-LOGIN through 70B: the parameters could not be split (not built)");
    return ue_automatic_login_off(&f, "through 70B", why, why_max);
}

/* UE-AUTOMATIC-LOGIN at @ (lane B section 5.25, runs MUAL1T to MUAL3T as SYSTEM): Y 0 prints nothing of its own and
 * gives the @ back - the empty line before the @ as CC gives it. Lane 2 boot 691 (row NOTIS-UEAL1, SYSTEM on terminal
 * 1, terminal 39 a telnet terminal; nd-lang docs/measurements/notis-lane-2026-12-23.md, boot 691 section):
 *   - no parameters: ALL TERMINALS ? , ENABLE=1/DISABLE=0: , then after N TERMINAL NUMBER: (answered N, 1, 39);
 *   - N,0,39: nothing of its own, the @ back, and the log-in at 39 was SINTRAN's own again. ndmonlib never logs in
 *     into UE, so turning it off for one terminal of the system leaves nothing to change, as Y 0 does;
 *   - N,2,39: ILLEGAL PARAMETER.
 * Turning it on (Y,1 for all terminals, N,1,39, N,1,0 the own terminal) made the next log-in go into UE on real;
 * that needs a place per terminal (as BUGS M256) and the UE log-in (new-planc Q146), neither built, so those stop by
 * name. Other forms (N,0 of another number or of 0, a first answer other than Y or N, the Y path through the
 * questions) are not measured and stop by name. */
static int ue_automatic_login_at_prompt(const Fields *f, char *why, size_t why_max)
{
    long n = 0;
    const char *all = field(f, 0);
    const char *en = field(f, 1);
    const bool no_all = strcasecmp(all, "N") == 0;
    if (f->n == 3 && no_all && strcmp(en, "2") == 0 && decimal(field(f, 2), &n) && n == 39)
        return refuse_framed(MON_ERR_ILLEGAL_PARAMETER);
    if (f->n == 3 && no_all && strcmp(en, "0") == 0 && decimal(field(f, 2), &n) && n > 0 && n <= 03777 &&
        is_terminal((uint32_t)n))
    {
        mon_command_put_text("\r\n");
        return MON_COMMAND_DONE;
    }
    if ((f->answered & 1u) != 0u && !no_all)
        return no(why, why_max, "UE-AUTOMATIC-LOGIN at @: Y given at the question ALL TERMINALS ? (not measured)");
    const int r = ue_automatic_login_off(f, "at @", why, why_max);
    if (r == MON_COMMAND_DONE)
        mon_command_put_text("\r\n");
    return r;
}

/* The questions: none until the line has stopped; after Y and the second answer, no third question (Y,0 and Y,1
 * are complete with two). */
static int ue_automatic_login_before_ask(const Fields *f, const char *text, char *why, size_t why_max)
{
    (void)text;
    if (f->n == 2 && strcasecmp(field(f, 0), "Y") == 0)
        return ue_automatic_login_at_prompt(f, why, why_max);
    return MON_COMMAND_ASK;
}

static int run_ue_automatic_login(const Fields *f, const char *text, char *why, size_t why_max)
{
    (void)text;
    return ue_automatic_login_at_prompt(f, why, why_max);
}

long long mon_command_hold_wait_ms(void) {
    return s_hold_ms;
}

/* After an ESCAPE: at the @ prompt one empty line, then the prompt (HOLD 40,2 on lane 2). In a MODE job (HOLD 40,2
 * in HLDM2:MODE) two, and the job ended: the line after the HOLD was not carried out and no BATCH JOB ABORTED was
 * printed; the second line and the end are those of the restart after an abort (mon_mode_escape). ESCAPE in a job
 * of more than one level and in a batch job were not measured. */
int mon_command_wait_end(bool escaped, MonCommandStep* step) {
    if (s_wait_kind == WAIT_TERMINAL_STATUS) {
        /* a TERMINAL-STATUS interval (boot 185): the time ran out, the list again and the next wait; an ESCAPE ends
         * it with the CR LF the list without an interval ends with, then the @ */
        if (escaped) {
            s_wait_kind = WAIT_HOLD;
            mon_command_put_text("\r\n");
            return MON_COMMAND_DONE;
        }
        const int r = terminal_status_from_program(s_ts_terminal, step->why, sizeof step->why);
        if (r != MON_COMMAND_DONE) {
            s_wait_kind = WAIT_HOLD;
            return r;
        }
        step->wait_ms = s_hold_ms;
        return MON_COMMAND_WAIT;
    }
    if (!escaped) return MON_COMMAND_DONE;
    if (mon_mode_running() && mon_mode_depth() > 1)
        return no(step->why, sizeof step->why, "ESCAPE during HOLD in a MODE job inside another (not measured)");
    mon_command_put_text("\r\n");
    if (mon_mode_running()) mon_mode_escape();
    return MON_COMMAND_DONE;
}

/* ---- DISABLE-ESCAPE-FUNCTION, ENABLE-ESCAPE-FUNCTION ---- */

/* Ported from S3CP (L07 carve, 003-S3CP.bin at 030000B; command table rows 100 and 101): CDESC 075671B
 * stores 1 and CEESC 075676B stores 0 as the flag (B-200B), then both go to 075701B:
 *   1. AGPAR 035705B reads the terminal number. Empty: the own terminal (075731B, the output datafield
 *      or the input datafield it points to). Not a number: the reader prints ILLEGAL PARAMETER with a
 *      CR LF on both sides.
 *   2. LOGPH 010376B finds the number's datafield; none, or one that is no terminal (word 3 bits 5
 *      and 4 both clear, 075706B-075714B): ILLEGAL PARAMETER (075756B), no CR LF of its own.
 *   3. Another terminal than the own (075717B): MON 64B with 25B YOU ARE NOT AUTHORIZED TO DO THIS
 *      unless the command processor's word B-141B is 2 (SYSTEM on lane 2, LANE2 refused).
 *   4. DFLAG (datafield -12B) bit 13 (5IESC) set by DISABLE, cleared by ENABLE (075736B-075747B);
 *      a terminal whose word 3 bit 4 is set also has its driver told (075753B, CCESC).
 * At the @ prompt the command processor writes CR LF before the next @.
 * Measured on lane 2 (nd-lang docs/measurements/escape-function-2026-12-10.md; command files DEF1 and
 * DEF2, probes DEFA to DEFE): LANE2 and SYSTEM on terminal 1, SYSTEM on the telnet terminal 39.
 * Empty, 1 and "1,2" (the second number not read): an empty line; X: empty line, ILLEGAL PARAMETER,
 * empty line; 0, 2 and 670 (no terminals): ILLEGAL PARAMETER and CR LF; 39 by LANE2: empty line,
 * YOU ARE NOT AUTHORIZED TO DO THIS, empty line; 1 by SYSTEM on 39: terminal 1's ESCAPE went off and
 * on again. ESCAPE stays off past the program's end and the next programs, and is on again after a
 * log-out and a new log-in (mon_session_logout). Not measured, stopped by name: user RT, a terminal
 * of the system nobody uses. */
static int escape_function(const char* number, bool enable, const char* end, bool at_prompt,
                           char* why, size_t why_max) {
    MonSession* t;
    if (terminal_of_end(number, &t, end) != 0) return MON_COMMAND_DONE;
    if (t && t->link)   /* CCESC sends the TAD partner 7CESC (075753B); for this command not measured */
        return no(why, why_max, "DISABLE/ENABLE-ESCAPE-FUNCTION of a terminal reached over XMSG (a TAD): "
                                "what its driver sends was not measured for this command");
    if (t != mon_session()) {
        if (strcmp(mon_session()->user, "RT") == 0)
            return no(why, why_max, "DISABLE/ENABLE-ESCAPE-FUNCTION of another terminal by user RT (not measured)");
        if (strcmp(mon_session()->user, "SYSTEM") != 0) {
            if (!at_prompt)
                return no(why, why_max, "DISABLE/ENABLE-ESCAPE-FUNCTION of another terminal from a program "
                                        "by another user than SYSTEM (not measured)");
            return refuse_framed(MON_ERR_NOT_AUTHORIZED);
        }
        if (!t)
            return no(why, why_max, "DISABLE/ENABLE-ESCAPE-FUNCTION of a terminal nobody uses (not measured)");
        mon_escape_enabled_of(t, 1u, enable);   /* that session's own terminal, device 1 */
    } else {
        mon_set_escape_enabled(1u, enable);   /* the own terminal's datafield, device 1 here as in 71B */
    }
    mon_command_put_text(end);
    return MON_COMMAND_DONE;
}

static int run_escape_function(const Fields* f, bool enable, char* why, size_t why_max) {
    return escape_function(field(f, 0), enable, "\r\n", true, why, why_max);
}

static int run_disable_escape(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)text;
    return run_escape_function(f, false, why, why_max);
}

static int run_enable_escape(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)text;
    return run_escape_function(f, true, why, why_max);
}

/* The same commands given by an ND-100 program, through 70B and 317B (the same routine): back at P+1, A D T X
 * as loaded, nothing printed when carried out (nd-lang probes MONSK, MONSM, DEFA to DEFE, lane 2; the text of
 * IN-CONV-XX-A03 and IN-LINK-XX-B01 is "DISABLE-ESCAPE-FUNC,,,"). The forms measured: "NAME," then the
 * number, its end at the next comma (",,,", ",", ",1", ",1,2", ",X", ",0", ",2"). A text that begins with
 * spaces is no command (MONSL, MONSN) and does not reach here; "NAME" alone and "NAME 1" from a program were
 * not measured and stop by name. */
static int escape_from_program(const char* params, bool enable, char* why, size_t why_max) {
    char number[16];
    size_t n = 0;
    const char* p = params;
    if (*p != ',')
        return no(why, why_max, "DISABLE/ENABLE-ESCAPE-FUNCTION from a program in another form than \"NAME,\" "
                                "and a number");
    p++;
    while (*p == ' ') p++;
    while (p[n] && p[n] != ',') n++;
    while (n > 0 && p[n - 1] == ' ') n--;
    if (n >= sizeof number)
        return no(why, why_max, "DISABLE/ENABLE-ESCAPE-FUNCTION from a program with a terminal number this long");
    memcpy(number, p, n);
    number[n] = '\0';
    return escape_function(number, enable, "", false, why, why_max);
}

/* DEFINE-ESCAPE-CHARACTER from an ND-100 program. The L07 carve, S3CP routine DEFES 075506B (command table row
 * 102; NDInsight re/command-processor DEFES page, 2026-12-25): the terminal number is read as for
 * DISABLE-ESCAPE-FUNCTION (empty: the own terminal), then the character; an empty character is 33B. The
 * character goes into the right byte of the datafield word -16, the left byte kept (ndmonlib holds the escape
 * character only, so there is no left byte here). Nothing is printed. Only ",," (the own terminal, the
 * character left empty) is built; every other form waits for probe MDEC on lane 2 and stops by name. */
static int define_escape_from_program(const char* params, char* why, size_t why_max) {
    if (!params || strcmp(params, ",,") != 0)
        return no(why, why_max, "DEFINE-ESCAPE-CHARACTER from a program in another form than \",,\" (not measured)");
    mon_set_escape_char(1u, 033u);   /* the own terminal's datafield, device 1 here as in 71B */
    return MON_COMMAND_DONE;
}

static int disable_escape_from_program(const char* params, char* why, size_t why_max) {
    return escape_from_program(params, false, why, why_max);
}

static int enable_escape_from_program(const char* params, char* why, size_t why_max) {
    return escape_from_program(params, true, why, why_max);
}
/* ---- OPERATOR, SET-AVAILABLE, SET-UNAVAILABLE (typed by SYSTEM on terminal 1 of lane 2, nd-lang
 * docs/measurements/operator-available-schedule-2026-12-09.md) ---- */

/* The text after the command name: the spaces before it are not part of it ("OPERATOR  two  spaces " printed
 * "TWO  SPACES ", lane 2); the spaces inside and after it are. */
static const char* own_text(const char* text) {
    while (*text == ' ') text++;
    return text;
}

/* OPERATOR <text> (L07 OPERA 074752B): to the error device an empty line, "***hh.mm.ss TERMINAL nnnnnnn:", the
 * text, an empty line. Lane 2: OPERATOR HELLO THERE on terminal 1, error device not set, printed it on terminal 1.
 * OPERATOR alone asks "MESSAGE: " and prints the answer the same way. Through 70B from an ND-100 program
 * (operator_from_program) the text ends with one CR LF, not two.
 * From another terminal (lane 2 boots 30 and 32, terminal 39, SYSTEM, both forms, nothing typed on the console in
 * between in boot 32): the console got CR LF, "***09.36.55 TERMINAL     39:", CR LF, the text, CR LF - one CR LF
 * after the text for both forms; the typed form gave the caller's own terminal an empty line, 70B gave it nothing.
 * So the block is the error device's and the second CR LF of the terminal-1 form is the caller's empty line.
 * Not measured, so stopped by name: an error device other than 1, no text inside a MODE job, an empty answer. */
static int operator_print(const char* text, bool from_program, char* why, size_t why_max) {
    char block[320];
    struct tm t;
    uint16_t dev = 1u;
    int n;
    size_t len;
    if (mon_error_device_get(&dev) && dev != 1u)
        return no(why, why_max, "OPERATOR with an error device other than 1 (not measured)");
    if (!mon_date_host_to_sintran(mon_clock_now(), &t)) return no(why, why_max, "OPERATOR: no time of day");
    n = snprintf(block, sizeof block, "\r\n***%02d.%02d.%02d TERMINAL%7u:\r\n", t.tm_hour, t.tm_min, t.tm_sec,
                 (unsigned)mon_session()->terminal_no);
    if (n < 0 || (size_t)n + strlen(text) + 3u > sizeof block)
        return no(why, why_max, "OPERATOR: the text is longer than this build keeps");
    len = (size_t)n;
    /* the text in capitals, spaces as typed: "OPERATOR  two  spaces " printed "TWO  SPACES " (lane 2) */
    for (const char* p = text; *p; p++) block[len++] = (char)toupper((unsigned char)*p);
    block[len++] = '\r';
    block[len++] = '\n';
    block[len] = '\0';
    if (mon_session()->terminal_no == 1u) {
        mon_command_put_text(block);
    } else {
        /* device 2 from a terminal other than 1 is the console (mon_terminal_put_other) */
        MonContext c;
        memset(&c, 0, sizeof c);
        if (mon_terminal_put_other(&c, 2u, (const uint8_t*)block, len) != MON_OUT_DONE)
            return no(why, why_max, c.halt_reason ? c.halt_reason : "OPERATOR: the console took no output");
    }
    if (!from_program) mon_command_put_text("\r\n"); /* the caller's empty line */
    return MON_COMMAND_DONE;
}

static int run_operator(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)f;
    text = own_text(text);
    if (text[0] == '\0') {
        if (mon_mode_running()) return no(why, why_max, "OPERATOR without a text inside a MODE job (not measured)");
        snprintf(why, why_max, "MESSAGE: ");
        return MON_COMMAND_ASK;
    }
    return operator_print(text, false, why, why_max);
}

/* OPERATOR through 70B from an ND-100 program (FILE-TEST-48, FILE-TEST-32). Lane 2, SYSTEM on terminal 1, a
 * background program (nd-lang probe MPAF case 1, docs/measurements/round22-lane2-2026-12-13.md section 1):
 * OPERATOR HELLO FROM MPAF printed CR LF, "***09.34.22 TERMINAL      1:", CR LF, HELLO FROM MPAF and one CR LF
 * (two at the @ prompt), back at P+1 with A D T X as loaded. */
static int operator_from_program(const char* params, char* why, size_t why_max) {
    const char* text = own_text(params ? params : "");
    /* No text: "MESSAGE: " is asked at the terminal and the answer printed the same way (nd-lang probe MPAP
     * case 1, lane 2, round24-lane2-2026-12-13.md: MESSAGE: HELLO, the RETURN's CR LF, an empty line,
     * "***09.34.28 TERMINAL      1:", HELLO, CR LF; P+1, A D T X as loaded). The asking and reading:
     * mon_command_line_nd100 (mon_command.c). */
    if (text[0] == '\0') {
        snprintf(why, why_max, "MESSAGE: ");
        return MON_COMMAND_ASK;
    }
    return operator_print(text, true, why, why_max);
}

/* SET-AVAILABLE (L07 SETAV 073654B): an empty line; the log-in is open on every terminal again. SET-AVAILABLE X
 * printed the same (the parameter is not looked at). Only SYSTEM may (class 2: PROTECTED COMMAND before this). */
static int run_set_available(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)f; (void)text; (void)why; (void)why_max;
    mon_system()->unavailable = false;
    mon_system()->unavailable_text[0] = '\0';
    mon_command_put_text("\r\n");
    return MON_COMMAND_DONE;
}

/* SET-UNAVAILABLE <text> (L07 SETUN 073616B): an empty line. SET-UNAVAILABLE alone asks "EXTRA TEXT: " (lane 2;
 * the answer TEMPORARILY CLOSED printed an empty line). What a log-in then gets: mon_login_begin. Only a text that
 * ends in '$' was seen at a log-in (DOWN FOR MAINT.$AT 11:30$); one that does not, and no text inside a MODE job,
 * stop by name. */
static int run_set_unavailable(const Fields* f, const char* text, char* why, size_t why_max) {
    (void)f;
    text = own_text(text);
    const size_t n = strlen(text);
    if (n == 0u) {
        if (mon_mode_running())
            return no(why, why_max, "SET-UNAVAILABLE without a text inside a MODE job (not measured)");
        snprintf(why, why_max, "EXTRA TEXT: ");
        return MON_COMMAND_ASK;
    }
    if (text[n - 1u] != '$')
        return no(why, why_max, "SET-UNAVAILABLE with a text that does not end in $ (the log-in's text not measured)");
    for (const char* p = text; *p; p++) {
        if (*p >= 'a' && *p <= 'z')
            return no(why, why_max, "SET-UNAVAILABLE with small letters (the log-in's text not measured)");
    }
    if (n >= sizeof mon_system()->unavailable_text) return no(why, why_max, "SET-UNAVAILABLE with a text this long");
    snprintf(mon_system()->unavailable_text, sizeof mon_system()->unavailable_text, "%s", text);
    mon_system()->unavailable = true;
    mon_command_put_text("\r\n");
    return MON_COMMAND_DONE;
}

/* SCHEDULE <device>,...,<device> (L07 SCEDU 105014B in S3CP; NDInsight carve L-VSX-500 re/segments-ref/003-S3CP).
 * SCEDU takes the numbers one by one (the loop 105115B-105142B): a number below the one before gives error 31
 * (105121B-105126B), checked before the number is turned into a device by LOGPH (010376B); no device gives error 14
 * (105133B, 105144B); a device is reserved with MON 122B (105141B) and return flag 0, so a device held by another
 * user waits (ND-60062-01D System Documentation, "SCHEDULE Command Routine").
 * Measured by SYSTEM on terminal 1 of lane 2 (nd-lang docs/measurements/operator-available-schedule-2026-12-09.md
 * sections 5 and 10): the numbers are octal, B or b after them or not (503, 503B, 503b); SCHEDULE alone, 77, 503 (twice)
 * and 1205 print an empty line; 5 and 767B print an empty line and DEVICE NUMBER OUT OF RANGE; 5,503 the same; 503,5
 * an empty line and DEVICES MUST BE SCHEDULED IN ASCENDING ORDER. Accepted are exactly the numbers whose input part
 * 122B reserved on the same pack (mon_reservable_device: 77B, 503B and 1205B 1; 5 and 767B 0); that is all the five
 * numbers tell, so a number 122B was not measured on stops by name. LIST-DEVICE 1205,0 after SCHEDULE 1205 said NOT
 * RESERVED, so nothing is kept reserved here. Not measured, each stops by name: a number that is not octal (9999 once
 * gave ANOTHER DEVICE ALREADY RESERVED), a device another user holds (SINTRAN III waits), what an earlier reservation of
 * the user's own does (SCEDU's check 105065B-105112B). */
static int run_schedule(const Fields* f, const char* text, char* why, size_t why_max) {
    uint32_t before = 0u;
    const char* p = own_text(text);
    (void)f;
    while (*p) {
        uint32_t n = 0u;
        size_t digits = 0u;
        while (*p >= '0' && *p <= '7') {
            n = n * 8u + (uint32_t)(*p++ - '0');
            if (++digits > 6u) return no(why, why_max, "SCHEDULE with a number this long (not measured)");
        }
        if (*p == 'B' || *p == 'b') p++;
        while (*p == ' ') p++;
        if (digits == 0u || (*p != ',' && *p != '\0'))
            return no(why, why_max, "SCHEDULE with a parameter that is not an octal number (not measured)");
        if (*p == ',') p++;
        while (*p == ' ') p++;
        if (n < before) {
            mon_command_put_text("\r\nDEVICES MUST BE SCHEDULED IN ASCENDING ORDER\r\n");
            return MON_COMMAND_DONE;
        }
        before = n;
        const int known = mon_reservable_device(n, 0u);
        if (known == 0) {
            mon_command_put_text("\r\nDEVICE NUMBER OUT OF RANGE\r\n");
            return MON_COMMAND_DONE;
        }
        if (known < 0) return no(why, why_max, "SCHEDULE of a device 122B was not measured on");
        const ReservationEntry* e = &mon_system()->reservations[n];
        if ((e->reserved_input && e->input_session != mon_session()) || e->input_rt != NULL)
            return no(why, why_max, "SCHEDULE of a device another user holds (SINTRAN III waits; not built)");
    }
    mon_command_put_text("\r\n");
    return MON_COMMAND_DONE;
}

/* The table is hand-aligned: clang-format leaves it as it is (c-coding-standard reference/tooling.md section 2) */
/* clang-format off */
static const Row rows[] = {
    {"CREATE-FILE", PROMPT | PROGRAMS, mon_command_create_file, run_create_file,
     {"FILE NAME: ", "NUMBER OF PAGES: "}, true, false, NULL, JOB_NOT_ASKED, false},
    {"DELETE-FILE", PROMPT | PROGRAMS, mon_command_delete_file, run_delete_file,
     {"FILE NAME: "}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"ENTER-DIRECTORY", PROMPT | MON_DOOR_70B_ND100, enter_directory_from_program, run_enter_directory, {NULL}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"RELEASE-DIRECTORY", PROMPT | MON_DOOR_70B_ND100, release_directory_from_program, run_release_directory, {"DIRECTORY NAME: "}, false, false, NULL,
     JOB_NOT_MEASURED, false},
    {"SET-TEMPORARY-FILE", PROMPT | MON_DOOR_70B_ND100, set_temporary_from_program, run_set_temporary_file, {"FILE NAME: "}, false, false, NULL, JOB_NOT_MEASURED,
     false},
    {"TERMINAL-MODE", PROMPT | MON_DOOR_70B_ND100 | MON_DOOR_317B, mon_command_terminal_mode,
     run_terminal_mode, {"CAPITAL LETTERS? ", "DELAY AFTER CR? ", "STOP ON FULL PAGE? "}, false, false,
     NULL, JOB_NOT_MEASURED, false},
    /* CC takes the line as it stands, any number of words of any length (CC lines of the lane-2 MODE files) */
    {"CC", PROMPT | MON_DOOR_70B_ND100, cc_from_program, run_cc, {NULL}, false, true, NULL, JOB_NOT_MEASURED, false},
    {"LIST-FILES", PROMPT | PROGRAMS | MON_DOOR_317B, list_files_from_program, run_list_files, {"FILE NAME: ", "OUTPUT FILE: "}, true, false, NULL, JOB_NOT_ASKED,
     true},
    {"FILE-STATISTICS", PROMPT | MON_DOOR_70B_ND100, file_statistics_from_program, run_file_statistics,
     {"FILE NAME: ", "OUTPUT FILE: "}, true, false, NULL, JOB_NOT_ASKED, true},
    {"COPY-FILE", PROMPT | MON_DOOR_70B_ND100, copy_file_from_program, run_copy_file, {"DESTINATION FILE: ", "SOURCE FILE: "}, true, false,
     NULL, JOB_NOT_MEASURED, true},
    {"SET-FILE-ACCESS", PROMPT | PROGRAMS, set_file_access_from_program, run_set_file_access,
     {"FILE NAME: ", "PUBLIC ACCESS (R,W,A,C,D IN COMBINATIONS OR N): ", "FRIEND ACCESS (R,W,A,C,D IN COMBINATIONS OR N): ",
      "OWN ACCESS (R,W,A,C,D IN COMBINATIONS OR N): "}, true, false, NULL, JOB_NOT_MEASURED, false},
    {"EXPAND-FILE", MON_DOOR_70B_ND500, expand_file_from_program, NULL, {NULL}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"RENAME-FILE", PROMPT | PROGRAMS, rename_file_from_program, run_rename_file, {"FILE NAME: ", "NEW FILE NAME AND TYPE: "}, true,
     false, NULL, JOB_NOT_ASKED, false},
    {"LIST-USERS", PROMPT | MON_DOOR_70B_ND100, list_users_from_program, run_list_users, {"USER NAME: ", "OUTPUT FILE: "}, true, false, NULL, JOB_NOT_ASKED, true},
    {"CREATE-USER", PROMPT | MON_DOOR_70B_ND100, create_user_from_program, run_create_user, {"USER NAME: "}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"SET-DEFAULT-FILE-ACCESS", PROMPT | MON_DOOR_70B_ND100, set_default_access_from_program,
     run_set_default_file_access, {NULL}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"GIVE-USER-SPACE", PROMPT | MON_DOOR_70B_ND100, give_user_space_from_program, run_give_user_space, {"USER NAME: ", "NUMBER OF PAGES: "}, true, false,
     system_only, JOB_NOT_MEASURED, false},
    {"TAKE-USER-SPACE", PROMPT, NULL, run_take_user_space, {NULL}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"GIVE-OBJECT-BLOCKS", PROMPT, NULL, run_give_object_blocks, {NULL}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"DELETE-USER", PROMPT, NULL, run_delete_user, {"USER NAME: "}, false, false, system_only, JOB_NOT_MEASURED, false},
    {"CREATE-FRIEND", PROMPT | MON_DOOR_70B_ND100, create_friend_from_program, run_create_friend, {"FRIEND NAME: "}, true, false, NULL, JOB_NOT_MEASURED, true},
    {"DELETE-FRIEND", PROMPT, NULL, run_delete_friend, {"FRIEND NAME: "}, true, false, NULL, JOB_NOT_MEASURED, true},
    {"SET-FRIEND-ACCESS", PROMPT | MON_DOOR_70B_ND100, set_friend_access_from_program, run_set_friend_access,
     {"FRIEND NAME: ", "ACCESS (R,W,A,C,D IN COMBINATIONS OR N): "}, true, false, NULL, JOB_NOT_MEASURED, true},
    {"LIST-FRIENDS", PROMPT, NULL, run_list_friends, {"FRIEND NAME: ", "OUTPUT FILE: "}, true, false, NULL,
     JOB_NOT_MEASURED, true},
    {"SET-INITIAL-FRIEND-ACCESS", PROMPT, NULL, run_set_initial_friend_access,
     {"ACCESS (R,W,A,C,D IN COMBINATIONS OR N): "}, true, false, system_before_ask, JOB_NOT_MEASURED, true},
    {"SET-TERMINAL-TYPE", PROMPT | MON_DOOR_70B_ND100, set_terminal_type_from_program, run_set_terminal_type, {"TERMINAL NUMBER: ", "TERMINAL TYPE: "},
     false, false, check_terminal, JOB_NOT_MEASURED, false},
    {"GET-TERMINAL-TYPE", PROMPT | MON_DOOR_70B_ND100, get_terminal_type_from_program, run_get_terminal_type, {"TERMINAL NUMBER: "}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"GOTO-USER", PROMPT, NULL, run_goto_user, {"NUMBER (OCT): "}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"LOAD-BINARY", PROMPT, NULL, run_load_binary, {"FILE NAME: "}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"PLACE-BINARY", PROMPT, NULL, run_place_binary, {"FILE NAME: "}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"ENABLE-TERMINATION-HANDLING", PROMPT | MON_DOOR_70B_ND100, termination_from_program, run_enable_termination, {"RT OR BACKGROUND? ", "TERMINAL NUMBER: "},
     false, false, termination_before_ask, JOB_NOT_MEASURED, false},
    {"DISABLE-TERMINATION-HANDLING", PROMPT | MON_DOOR_70B_ND100, disable_termination_from_program, run_disable_termination, {"RT OR BACKGROUND? ", "TERMINAL NUMBER: "},
     false, false, termination_before_ask, JOB_NOT_MEASURED, false},
    {"SET-LOCAL-MODE", PROMPT | MON_DOOR_70B_ND100, set_local_mode_from_program, run_set_local_mode, {NULL}, false,
     false, NULL, JOB_NOT_MEASURED, false},
    {"CLEAR-DEVICE", PROMPT, NULL, run_clear_device, {"LOGICAL UNIT NUMBER (OCT): "}, false, false, NULL,
     JOB_NOT_MEASURED, false},
    {"STOP-TERMINAL", PROMPT, NULL, run_stop_terminal, {"TERMINAL NUMBER: "}, false, false, NULL, JOB_NOT_MEASURED,
     false},
    {"HELP", PROMPT, NULL, run_help, {"COMMAND: ", "OUTPUT FILE: "}, false, false, NULL, JOB_ASKS, false},
    {"DATCL", PROMPT | MON_DOOR_70B_ND100, datcl_from_program, run_datcl, {NULL}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"WHO-IS-ON", PROMPT, NULL, run_who_is_on, {NULL}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"TIME-USED", PROMPT, NULL, run_time_used, {NULL}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"MODE", PROMPT | MON_DOOR_70B_ND100 | MON_DOOR_317B, mode_from_program, run_mode, {"INPUT FILE: ", "OUTPUT FILE: "}, false, false, mode_before_ask, JOB_ASKS, false},
    {"LOGOUT", PROMPT | MON_DOOR_70B_ND100, logout_from_program, run_logout, {NULL}, false, true, NULL, JOB_NOT_MEASURED, false},
    {"ENTER", PROMPT, NULL, run_enter, {NULL}, false, true, NULL, JOB_NOT_MEASURED, false},
    {"CLEAR-PASSWORD", PROMPT, NULL, run_clear_password, {NULL}, false, true, NULL, JOB_NOT_MEASURED, false},
    {"CHANGE-PASSWORD", PROMPT, NULL, NULL, {NULL}, false, true, NULL, JOB_NOT_MEASURED, false},
    {"LOAD-REENTRANT-SEGMENT", PROMPT, NULL, run_load_reentrant, {"FILE NAME:", "SEGMENT NAME: "}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"DUMP-PROGRAM-REENTRANT", PROMPT, NULL, run_dump_program_reentrant, {NULL}, false, false, NULL,
     JOB_NOT_MEASURED, false},
    {"DEFINE-REENTRANT-PROGRAM", PROMPT, NULL, run_define_reentrant_program, {NULL}, false, false, NULL,
     JOB_NOT_MEASURED, false},
    {"DUMP-REENTRANT", PROMPT, NULL, run_dump_reentrant, {NULL}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"LIST-REENTRANT", PROMPT, NULL, run_list_reentrant, {NULL}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"UNFIX", PROMPT, NULL, run_unfix, {NULL}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"LOOK-AT", PROMPT, NULL, run_look_at, {NULL}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"RT-LOADER", PROMPT, NULL, run_rt_loader, {NULL}, false, true, NULL, JOB_NOT_MEASURED, false},
    {"RT", PROMPT | MON_DOOR_70B_ND100, rt_from_program, run_rt, {NULL}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"ABORT", PROMPT, NULL, run_abort, {NULL}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"SET", PROMPT, NULL, run_set, {NULL}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"INTV", PROMPT, NULL, run_intv, {NULL}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"CLADJ", PROMPT, NULL, run_cladj, {NULL}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"LIST-TIME-QUEUE", PROMPT, NULL, run_list_time_queue, {NULL}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"PRIOR", PROMPT, NULL, run_prior, {NULL}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"LIST-RT-DESCRIPTION", PROMPT, NULL, run_list_rt_description, {"RT-PROGRAM (NAME OR ADDRESS (OCT)): "}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"LIST-SEGMENT", PROMPT, NULL, run_list_segment, {"SEGMENT (NAME OR NUMBER (OCT)): "}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"LIST-SPOOLING-QUEUE", PROMPT, NULL, run_list_spooling, {"PERIPHERAL FILE NAME: "}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"LIST-SPOOLING-FORM", PROMPT, NULL, run_list_spooling, {"PERIPHERAL FILE NAME: "}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"LIST-REMOTE-QUEUE", PROMPT, NULL, run_list_remote_queue, {"REMOTE COMPUTER: "}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"LIST-TITLE", PROMPT, NULL, run_list_title, {NULL}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"LIST-EXECUTION-QUEUE", PROMPT, NULL, run_list_execution_queue, {NULL}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"LIST-RT-PROGRAMS", PROMPT, NULL, run_list_rt_programs, {"OUTPUT FILE: "}, false, false, NULL, JOB_NOT_MEASURED,
     false},
    {"LIST-SERVERS", PROMPT, NULL, run_list_servers, {"OUTPUT FILE: "}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"LIST-RT-ACCOUNT", PROMPT, NULL, run_list_rt_account, {NULL}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"START-RT-ACCOUNT", PROMPT, NULL, run_start_rt_account, {"RT PROGRAM:"}, false, false, NULL, JOB_NOT_MEASURED,
     false},
    {"STOP-RT-ACCOUNT", PROMPT, NULL, run_stop_rt_account, {"RT PROGRAM:"}, false, false, NULL, JOB_NOT_MEASURED,
     false},
    {"BATCH", PROMPT, NULL, run_batch, {NULL}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"SET-ERROR-DEVICE", PROMPT | MON_DOOR_70B_ND100, set_error_device_from_program, run_set_error_device, {NULL}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"GET-ERROR-DEVICE", PROMPT | MON_DOOR_70B_ND100, get_error_device_from_program, run_get_error_device, {NULL}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"LIST-INITIAL-COMMANDS", PROMPT, NULL, run_list_initial_commands, {"OUTPUT FILE: "}, false, false, NULL,
     JOB_NOT_MEASURED, false},
    {"DISABLE-ESCAPE-FUNCTION", PROMPT | MON_DOOR_70B_ND100, disable_escape_from_program, run_disable_escape, {"TERMINAL NUMBER: "}, false, false, NULL,
     JOB_NOT_MEASURED, false},
    {"ENABLE-ESCAPE-FUNCTION", PROMPT | MON_DOOR_70B_ND100, enable_escape_from_program, run_enable_escape, {"TERMINAL NUMBER: "}, false, false, NULL,
     JOB_NOT_MEASURED, false},
    {"DEFINE-ESCAPE-CHARACTER", MON_DOOR_70B_ND100, define_escape_from_program, NULL, {NULL}, false, false, NULL,
     JOB_NOT_MEASURED, false},
    {"LIST-BATCH-PROCESS", PROMPT, NULL, run_list_batch_process, {NULL}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"ABORT-BATCH", PROMPT, NULL, run_abort_batch, {"BATCH NUMBER: "}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"APPEND-BATCH", PROMPT, NULL, run_append_batch, {"BATCH NUMBER: ", "INPUT FILE: ", "OUTPUT FILE: "}, false,
     false, NULL, JOB_NOT_MEASURED, false},
    {"LIST-BATCH-QUEUE", PROMPT, NULL, run_list_batch_queue, {"BATCH NUMBER: "}, false, false, NULL,
     JOB_NOT_MEASURED, false},
    {"DELETE-BATCH-QUEUE-ENTRY", PROMPT, NULL, run_delete_batch_queue_entry, {NULL}, false, false, NULL,
     JOB_NOT_MEASURED, false},
    {"LIST-RTOPEN-FILES", PROMPT | MON_DOOR_70B_ND100, list_rtopen_files_from_program, run_list_rtopen_files,
     {NULL}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"LIST-OPEN-FILES", PROMPT, NULL, run_list_open_files, {"OUTPUT FILE: "}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"CONNECT-FILE", PROMPT | MON_DOOR_70B_ND100, connect_file_from_program, run_connect_file,
     {"FILE NAME: ", "FILE NUMBER (OCT): ", "ACCESS MODE (R,W,RW,RX,WX,WA,RC,WC): "}, false, false, NULL,
     JOB_NOT_MEASURED, false},
    {"CLOSE-FILE", PROMPT | MON_DOOR_70B_ND100, close_file_from_program, run_close_file, {"FILE NUMBER (OCT): "}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"SET-PERMANENT-OPEN", PROMPT | MON_DOOR_70B_ND500 | MON_DOOR_70B_ND100, set_permanent_open_from_program, run_set_permanent_open,
     {"FILE NUMBER (OCT): "}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"CLEAR-REENTRANT-SEGMENT", PROMPT, NULL, run_clear_reentrant_segment, {NULL}, false, false, NULL, JOB_NOT_MEASURED,
     false},
    {"DELETE-REENTRANT", PROMPT, NULL, run_delete_reentrant, {"NAME: "}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"HOLD", PROMPT | MON_DOOR_70B_ND100, hold_from_program, run_hold, {"NO. OF UNITS: ", "TIME UNIT: "}, false, false, NULL, JOB_ASKS, false},
    {"PRLS", MON_DOOR_70B_ND100, prls_from_program, NULL, {NULL}, false, false, NULL, JOB_NOT_MEASURED, false},
    {"UE-AUTOMATIC-LOGIN", PROMPT | MON_DOOR_70B_ND100, ue_automatic_login_from_program, run_ue_automatic_login,
     {"ALL TERMINALS ? ", "ENABLE=1/DISABLE=0: ", "TERMINAL NUMBER: "}, false, false, ue_automatic_login_before_ask,
     JOB_NOT_MEASURED, false},
    {"TERMINAL-STATUS", PROMPT | MON_DOOR_70B_ND100, terminal_status_from_program, run_terminal_status,
     {"TERMINAL NUMBER: ", "INTERVAL(SEC.): "}, false, false, NULL,
     JOB_NOT_MEASURED, false},
    {"DEFINE-TERMINATION-HANDLING", PROMPT | MON_DOOR_70B_ND100, define_termination_from_program, run_define_termination, {NULL}, false, true, NULL, JOB_NOT_MEASURED,
     false},
    {"NEXT-TERMINATION-COMMAND", PROMPT, NULL, run_next_termination, {NULL}, false, true, NULL, JOB_NOT_MEASURED,
     false},
    {"LIST-TERMINATION-HANDLING", PROMPT | MON_DOOR_70B_ND100, list_termination_from_program, run_list_termination,
     {"RT OR BACKGROUND? ", "OUTPUT FILE: "}, false, false, list_termination_before_ask,
     JOB_NOT_MEASURED, false},
    {"CLEAR-DEFAULT-DIRECTORY", MON_DOOR_70B_ND100, clear_default_directory_from_program, NULL, {NULL}, false, false, NULL,
     JOB_NOT_MEASURED, false},
    {"LIST-DIRECTORIES-ENTERED", PROMPT | MON_DOOR_70B_ND100, list_dirs_from_program, run_list_dirs, {NULL}, false,
     false, NULL,
     JOB_NOT_MEASURED, false},
    {"LIST-MASS-STORAGE-UNITS", MON_DOOR_70B_ND100, list_mass_from_program, NULL, {NULL}, false, false, NULL,
     JOB_NOT_MEASURED, false},
    {"DIRECTORY-STATISTICS", PROMPT | MON_DOOR_70B_ND100, dirstat_from_program, run_dirstat,
     {"DIRECTORY NAME: ", "OUTPUT FILE: "}, false, false, NULL,
     JOB_NOT_MEASURED, false},
    {"USER-STATISTICS", PROMPT | MON_DOOR_70B_ND100, user_statistics_from_program, run_user_statistics, {NULL}, false, false, NULL,
     JOB_NOT_MEASURED, false},
    {"APPEND-SPOOLING-FILE", MON_DOOR_70B_ND100, append_spooling_from_program, NULL, {NULL}, false, false, NULL,
     JOB_NOT_MEASURED, false},
    {"DELETE-USERS-FILES", MON_DOOR_70B_ND100, delete_user_files_from_program, NULL, {NULL}, false, false, NULL,
     JOB_NOT_MEASURED, false},
    {"OPERATOR", PROMPT | MON_DOOR_70B_ND100, operator_from_program, run_operator, {NULL}, false, true, NULL, JOB_NOT_MEASURED, false},
    {"SET-AVAILABLE", PROMPT, NULL, run_set_available, {NULL}, false, true, NULL, JOB_NOT_MEASURED, false},
    {"SET-UNAVAILABLE", PROMPT, NULL, run_set_unavailable, {NULL}, false, true, NULL, JOB_NOT_MEASURED, false},
    {"SCHEDULE", PROMPT, NULL, run_schedule, {NULL}, false, true, NULL, JOB_NOT_MEASURED, false},
    {"RTON", PROMPT, NULL, run_rton, {"RT-PROGRAM (NAME OR ADDRESS (OCT)): "}, false, false, NULL, JOB_NOT_MEASURED,
     false},
    /* RTOFF alone: not measured, stops in rt_named */
    {"RTOFF", PROMPT, NULL, run_rtoff, {NULL}, false, false, NULL, JOB_NOT_MEASURED, false},
};
/* clang-format on */
#define NROWS (sizeof rows / sizeof rows[0])

const char* mon_command_row_at(size_t index, unsigned* doors) {
    if (index >= NROWS) return NULL;
    if (doors) *doors = rows[index].doors;
    return rows[index].name;
}

static const Row* row_of(const char* command) {
    for (size_t i = 0; i < NROWS; i++) {
        if (strcmp(rows[i].name, command) == 0) return &rows[i];
    }
    return NULL;
}

MonCommandFn mon_command_at_door(const char* command, unsigned door) {
    const Row* r = row_of(command);
    s_door_now = door;
    return r && (r->doors & door) ? r->program_fn : NULL;
}

/* OPERATOR's question answered with RETURN alone through 70B (nd-lang probe MPAT, lane 2, round 26,
 * docs/measurements/round26-lane2-2026-12-13.md): MESSAGE:, the RETURN's CR LF, an empty line,
 * "***09.34.30 TERMINAL      1:", CR LF, the empty message and its CR LF; not asked again; P+1, A D T X as
 * loaded. Other commands: not measured. */
int mon_command_empty_answer_nd100(const char* command, char* why, size_t why_max) {
    const Row* r = row_of(command);
    if (r && r->program_fn == operator_from_program) return operator_print("", true, why, why_max);
    /* RELEASE-DIRECTORY, an empty answer to DIRECTORY NAME: (nd-lang probe RLDN 01, lane 2, SYSTEM): CR LF, FILES OPEN
     * ON THIS DIRECTORY (041B), CR LF, P+1, as an empty answer at the @ prompt (the main directory) */
    if (r && r->program_fn == release_directory_from_program)
        return refuse(041);
    snprintf(why, why_max, "an empty answer to the question of %s (not measured)", command);
    return MON_COMMAND_NOT_SUPPORTED;
}

int mon_command_empty_answer_is_parameter_nd100(const char* command) {
    const Row* r = row_of(command);
    /* CREATE-FILE's NUMBER OF PAGES: answered empty made a file of 0 pages, LIST-TERMINATION-HANDLING's OUTPUT FILE:
     * answered empty listed on the terminal (nd-lang probes MSLW and MSLV, lane 2, 2026-12-23) */
    return r != NULL && (r->program_fn == delete_user_files_from_program ||
                         r->program_fn == dirstat_from_program || r->program_fn == mon_command_create_file ||
                         r->program_fn == list_termination_from_program);
}

void mon_command_ask_params_nd100(const char* command, const char* given, char* out, size_t out_max) {
    const Row* r = row_of(command);
    const char* g = given ? given : "";
    if (out == NULL || out_max == 0) return;
    if (r != NULL && r->program_fn == mon_command_create_file) {
        /* the marker, then the name without its comma: the answer follows as ",<answer>" */
        size_t n = strlen(g);
        if (n > 0u && g[n - 1u] == ',') n--;
        (void)snprintf(out, out_max, "%c%.*s", MON_CREATE_FILE_ASKED, (int)n, g);
    }
    else if (r != NULL && r->program_fn == delete_user_files_from_program && strchr(g, ',') == NULL)
        (void)snprintf(out, out_max, "%s,", g);
    else if (r != NULL && r->program_fn == dirstat_from_program && g[strspn(g, " ")] == '\0')
        (void)snprintf(out, out_max, "%c",
                       DIRSTAT_ASKED); /* the answers follow the marker (dirstat_from_program) */
    else
        (void)snprintf(out, out_max, "%s", g);
}

/* HOLD given a count and then an empty TIME UNIT: through 70B (nd-lang probe MPAW, lane 2, round 28,
 * docs/measurements/round28-lane2-2026-12-13.md): "TIME UNIT: ", CR LF, then 104B's run-time error ERROR 12 AT
 * 52024 (the address after the MON 104B of the command body, L07 S3CP 052023B) and the program ended. Only
 * HOLD 1 was measured; other counts above 0 follow 104B's own rule (count above 0, unit not 1 to 4: MONQW). */
int mon_command_hold_empty_unit_nd100(const char* command, const char* params) {
    const Row* r = row_of(command);
    Fields f;
    long count;
    if (!r || r->program_fn != hold_from_program) return 0;
    memset(&f, 0, sizeof f);
    if (cut(params ? params : "", &f) != 0 || f.n != 1) return 0;
    return decimal(field(&f, 0), &count) && count >= 1 && count <= 32767;
}

/* A name against the host's own list: index, MON_COMMAND_NO_SUCH or MON_COMMAND_AMBIGUOUS. */
static int own_find(const char* name, size_t len, const char* const* own, size_t count, size_t* at) {
    size_t hits = 0;
    for (size_t i = 0; i < count; i++) {
        if (strlen(own[i]) == len && strncmp(own[i], name, len) == 0) {
            *at = i;
            return 0;
        }
        if (mon_command_fits(name, len, own[i])) {
            if (hits++ == 0) *at = i;
        }
    }
    return hits == 1u ? 0 : hits ? MON_COMMAND_AMBIGUOUS : MON_COMMAND_NO_SUCH;
}

size_t mon_command_own_clash(const char* const* own, size_t own_count) {
    for (size_t i = 0; i < own_count; i++) {
        if (mon_command_find(0, own[i], strlen(own[i]), NULL) != MON_COMMAND_NO_SUCH) return i + 1u;
    }
    return 0u;
}

/* ---- begin, answer ---- */

static int ask(struct MonCommandPending* p, const char* prompt, bool secret, MonCommandStep* step) {
    snprintf(p->prompt, sizeof p->prompt, "%s", prompt);
    step->prompt = p->prompt;
    step->secret = secret;
    return MON_COMMAND_ASK;
}

/* Ends the command: the pending record goes. */
static int end(int r) {
    mon_command_cancel();
    return r;
}

/* The same, except for a job on another system's files: the record stays, marked, until
 * mon_command_remote_poll gives the end (it holds the output file's name). */
static int end_or_remote(struct MonCommandPending* p, int r) {
    if (r != MON_COMMAND_REMOTE) return end(r);
    p->remote = true;
    return r;
}

int mon_command_remote_poll(MonCommandStep* step) {
    MonSession* s = mon_session();
    struct MonCommandPending* p = s ? s->pending_command : NULL;
    const bool mine = p && p->remote;
    const char* out = "";
    MonCommandLines lines = {0};
    int r;
    /* LIST-FILES <remote name>,<output file>: the lines go to the file, as run_list_files does for a
     * local listing. With no record (mon_command_list_files called straight) the terminal. */
    if (mine && strcmp(p->row->name, "LIST-FILES") == 0) out = field(&p->fields, 1);
    const bool to_file = out[0] && !output_is_terminal(out);
    r = mon_command_remote_poll_lines(to_file ? &lines : NULL, step->why, sizeof step->why);
    if (r == MON_COMMAND_REMOTE) {
        free(lines.buf);
        return r;
    }
    if (r == MON_COMMAND_DONE && to_file) {
        const int w = output_write(out, &lines, step->why, sizeof step->why);
        if (w < 0) r = MON_COMMAND_NOT_SUPPORTED;
        else if (w > 0) (void)refuse((uint32_t)w);
        else if (lines.error) (void)refuse(lines.error);
    }
    free(lines.buf);
    if (mine) {
        p->remote = false; /* the job is gone already */
        return end(r);
    }
    return r;
}

static int prompt_count(const Row* row) {
    int n = 0;
    while (n < 4 && row->prompts[n]) n++;
    return n;
}

/* A row with parameters cut: asks for the next one, or carries the command out. */
static int go_on(struct MonCommandPending* p, MonCommandStep* step) {
    const Row* row = p->row;
    const int want = prompt_count(row);
    Fields* f = &p->fields;
    if (row->before_ask) {
        const int r = row->before_ask(f, "", step->why, sizeof step->why);
        if (r != MON_COMMAND_ASK) return end(r);
    }
    if (f->n < want && mon_mode_running() && row->job != JOB_ASKS) {
        if (row->job == JOB_NOT_MEASURED)
            return end(no(step->why, sizeof step->why, "a question of this command inside a MODE job (not measured)"));
        return end_or_remote(p, row->fn(f, p->params, step->why, sizeof step->why));
    }
    if (f->n < want) return ask(p, row->prompts[f->n], false, step);
    const int r = row->fn(f, p->params, step->why, sizeof step->why);
    if (r == MON_COMMAND_WAIT) step->wait_ms = s_hold_ms;
    return end_or_remote(p, r);
}

/* The cut of a line or an answer into the fields. An answer with nothing in it is one empty
 * field. */
static int take(struct MonCommandPending* p, const char* text, bool answer) {
    Fields* f = &p->fields;
    const int before = f->n;
    int n;
    if (cut(text, f) != 0) return -1;
    if (answer && f->n == before) {
        if (f->n >= MAX_FIELDS) return -1;
        f->f[f->n++][0] = '\0';
        f->answered |= 1u << before;
        return 0;
    }
    n = f->n;
    /* "NAME," and "," ask for the parameter after the comma in the file system's commands; in the
     * others it is there and empty (HELP CRE, / SET-TERMINAL-TYPE ,). "," alone holds two fields:
     * the empty first one is there. */
    if (p->row->last_empty_asks && n - before > 1 && f->f[n - 1][0] == '\0') f->n--;
    for (int i = before; i < f->n; i++) {
        if (answer) f->answered |= 1u << i;
    }
    return 0;
}

static int change_password(struct MonCommandPending* p, MonCommandStep* step) {
    const int r = mon_command_change_password(p->params, p->answers[0], p->answers[1], &p->job,
                                              step->why, sizeof step->why);
    if (r == MON_COMMAND_ASK) {
        char prompt[sizeof step->why];
        snprintf(prompt, sizeof prompt, "%s", step->why);
        step->why[0] = '\0';
        if (p->asked >= 2) {
            (void)no(step->why, sizeof step->why, "the same question twice");
            return end(MON_COMMAND_NOT_SUPPORTED);
        }
        p->asked++;
        return ask(p, prompt, true, step);
    }
    if (r == MON_COMMAND_CHECK) {
        p->job_open = true;
        step->job = &p->job;
        return r;
    }
    return end(r);
}

/* A row that takes the text as it stands. */
static int whole(struct MonCommandPending* p, MonCommandStep* step) {
    char prompt[sizeof step->why];
    const int r = p->row->fn(&p->fields, p->params, step->why, sizeof step->why);
    if (r != MON_COMMAND_ASK) return end(r);
    snprintf(prompt, sizeof prompt, "%s", step->why);
    step->why[0] = '\0';
    if (p->asked++) {
        snprintf(step->why, sizeof step->why, "an empty answer to %.40s", prompt);
        return end(MON_COMMAND_NOT_SUPPORTED);
    }
    return ask(p, prompt, false, step);
}

/* Does "NAME," with nothing after the comma hold one empty parameter and ask nothing? Yes only where that was
 * measured: DISABLE-ESCAPE-FUNCTION, and ENABLE-ESCAPE-FUNCTION, (and DIS-ESC-FUN,) printed one empty line and no
 * TERMINAL NUMBER: on lane 2 (nd-lang create-user-entry-and-escape-function-2026-12-09.md section 3). The S3CP
 * routine that reads it is not read yet; for the other commands "NAME," alone is not measured (BUGS M94). */
static bool name_comma_empty(const Row* row) {
    return row->fn == run_disable_escape || row->fn == run_enable_escape;
}

/* The parameters of a file system command (3COMT word 1 = 177777B, s3cp_is_s3fs), read one by one as S3FS CLPAR
 * (044777B) reads them, from the line or the answer in p->line (mon_s3cp.c s3cp_clpar_text): spaces before passed
 * over, one space or comma after taken, at most 81 characters, a CR a missing parameter. A missing parameter is asked
 * at the terminal (046035B; go_on asks it) and the answer is read from its start (046072B), the parameters after it
 * from the same answer line; in a job it is left missing for go_on (046026B, and the JOB_* rows: BUGS). What follows
 * the parameters a command reads is never read. Which descriptor each command passes is not read yet
 * (S3CP-PARSER README "Not read yet"), so the text is checked by the command's body. */
static int clpar_fill(struct MonCommandPending* p, MonCommandStep* step, bool resume) {
    const int want = prompt_count(p->row);
    Fields* f = &p->fields;
    bool first = resume; /* only the first parameter starts at 046072B */
    while (f->n < want) {
        S3cpOut o;
        bool missing;
        const int r = s3cp_clpar_text(&p->line, 'S', first, &o, &missing);
        if (r == S3CP_NOT_PORTED) return end(no(step->why, sizeof step->why, o.why));
        if (r == S3CP_ASK || missing) break;
        const size_t n = strlen(o.text);
        if (f->n >= MAX_FIELDS || n >= FIELD_MAX)
            return end(no(step->why, sizeof step->why, "more or longer parameters than a field holds"));
        memcpy(f->f[f->n], o.text, n + 1u);
        if (resume) f->answered |= 1u << f->n; /* read from the answer line */
        f->n++;
        first = false;
    }
    return go_on(p, step);
}

/* A line that runs nothing: at the @ prompt SINTRAN III still ends it with CR LF before the next "@", as after CC
 * (lane 2, 2026-12-11, raw session log: "@\r\n\r\n@" for an empty line, the echo and then this CR LF;
 * nd-lang probe NINB: "34\r\n@\r\n\r\n@", the CR the program left; NDInsight
 * S3CP-PARSER/TEST-VECTORS.md V5, V6, V20-V23 "nothing", as V1 CC). Inside a MODE job nothing is printed, as
 * before: not measured there. */
static int empty_line(void) {
    if (!mon_mode_running()) mon_command_put_text("\r\n");
    return MON_COMMAND_EMPTY;
}

int mon_command_begin(const char* line, const char* const* own, size_t own_count,
                      MonCommandStep* step) {
    {
        /* A batch job's next line: its @HOLD is over (run_hold put it in the time queue) */
        MonSession *bs = mon_session();
        if (bs != NULL && mon_batch_of_session(bs) != 0u)
            mon_timeq_hold_end(bs);
    }
    const char* p = line ? line : "";
    char name[64];
    const char* command = NULL;
    struct MonCommandPending* pend;
    size_t len;
    int r;

    S3cpLine sl;
    /* COMAB walks all of 3COMT: the records of STOP-SYSTEM, RESTART-SYSTEM and COLD-START are there twice, so a
     * shortening of one fits two records, AMBIGUOUS COMMAND (lane 2: COLD, STOP-SYS, RESTART-S; nd-lang
     * docs/measurements/s3cp-command-table-lane2-2026-12-11.md) */
    const char* const* const list = s3cp_command_record_names;
    const size_t listed = S3CP_COMMAND_RECORDS;
    size_t at = 0;

    memset(step, 0, sizeof *step);
    mon_command_cancel();
    /* TERMINAL-STATUS's LAST COMMAND (MonSession.last_command): the line as given, its first 20 characters
     * (another terminal's row showed WHO-IS-ON typed at @: nd-lang probe TSTA, command file TST2) */
    (void)snprintf(mon_session()->last_command, sizeof mon_session()->last_command, "%.20s", p);
    mon_session()->last_command_answered = false;
    if (!s3cp_line_set(&sl, p, mon_mode_running()))
        return no(step->why, sizeof step->why, "a line longer than the line buffer");
    /* SINCO 051611B (mon_s3cp.c): an empty or all-space line runs nothing; else the word from the line's first
     * character, up to a character that is not a letter, digit, * or - */
    r = s3cp_sinco_word(&sl, name, sizeof name, &len);
    if (r == S3CP_LINE_EMPTY) return empty_line();
    step->params = p + sl.pos;
    if (r == S3CP_PAREN) {
        /* 051620B: a first '(' calls 070130B before the lookup (not read); the line goes to the program file as it
         * did before the port ((LANE2)ABC) */
        step->params = p;
        return MON_COMMAND_NO_SUCH;
    }
    if (len >= sizeof name) return MON_COMMAND_NO_SUCH; /* longer than any command */
    r = s3cp_comab(name, len, list, listed, &at);
    /* the empty-name record 255 (054073B, EXIT): a line that starts with a space, @, comma, dot... runs nothing */
    if (r == S3CP_RECORD_255) return empty_line();
    if (r == S3CP_AMBIGUOUS) {
        mon_command_prompt_ambiguous(); /* 051637B: MON 64 with 341B */
        return MON_COMMAND_DONE;
    }
    if (r == S3CP_NONE) {
        r = own_find(name, len, own, own_count, &step->own_index);
        return r == 0 ? MON_COMMAND_HOST : r;
    }
    command = list[at];
    step->command = command;
    /* The class check: after the lookup, before any question or parameter check, also for a
     * command ndmonlib does not carry out (RT XYZ was refused for LANE2 and UTILITY, got as far
     * as ILLEGAL PARAMETER for RT and SYSTEM; sintranx BUGS S37) */
    if ((int)s3cp_command_table[at].cls > mon_command_user_class(mon_session()->user)) {   /* word 3 */
        mon_command_prompt_protected();
        return MON_COMMAND_DONE;
    }
    const Row* row = row_of(command);
    if (!row || !(row->doors & MON_DOOR_PROMPT)) return MON_COMMAND_NO_ROW;

    pend = calloc(1, sizeof *pend);
    if (!pend) return no(step->why, sizeof step->why, "no memory");
    pend->row = row;
    mon_session()->pending_command = pend;
    /* Between the name and the parameters: one comma, or spaces (CREATE-FILE,CFC:DATA,0). Spaces
     * and then a comma: the first parameter is empty (CREATE-FILE , asked NUMBER OF PAGES:). */
    p += sl.pos;
    const bool name_comma = *p == ',';
    if (name_comma) p++;
    if (strlen(p) >= sizeof pend->params) {
        (void)no(step->why, sizeof step->why, "parameters this long");
        return end(MON_COMMAND_NOT_SUPPORTED);
    }
    {
        /* the parameters as the command body reads them: in capitals, TCI 027071B / ETCI 027170B */
        const char* up = sl.c + (p - line);
        snprintf(pend->params, sizeof pend->params, "%.*s", (int)strcspn(up, "\r"), up);
    }
    if (strcmp(command, "CHANGE-PASSWORD") == 0) {
        pend->password = true;
        return change_password(pend, step);
    }
    if (row->whole_text) return whole(pend, step);
    if (s3cp_is_s3fs(command) && prompt_count(row) > 0) {
        /* a row with no question texts (TAKE-USER-SPACE) does not say how many parameters its body reads: cut */
        pend->line = sl;
        pend->line.pos = (size_t)(p - line); /* after the word and the one comma that ends it */
        return clpar_fill(pend, step, false);
    }
    if (take(pend, pend->params, false) != 0) {
        (void)no(step->why, sizeof step->why, "more or longer parameters than were measured");
        return end(MON_COMMAND_NOT_SUPPORTED);
    }
    if (name_comma && name_comma_empty(row) && pend->fields.n == 0) {
        pend->fields.f[0][0] = '\0';   /* "NAME," : the one parameter is there and empty */
        pend->fields.n = 1;
    }
    return go_on(pend, step);
}

int mon_command_answer(const char* answer, MonCommandStep* step) {
    struct MonCommandPending* p = mon_session()->pending_command;
    memset(step, 0, sizeof *step);
    if (!p) return no(step->why, sizeof step->why, "no question is open");
    mon_session()->last_command_answered = true;
    /* TERMINAL-STATUS's LAST COMMAND is the line typed last, an answer too (nd-lang probe MTS1 c: CREATE-FILE answered
     * QQT:DATA and 0 showed 0) */
    if (answer)
        (void)snprintf(mon_session()->last_command, sizeof mon_session()->last_command, "%.20s",
                       answer);
    step->command = p->row->name;
    if (p->job_open) {
        p->job_open = false;
        return end(mon_command_password_done(&p->job, step->why, sizeof step->why));
    }
    if (!answer) return end(no(step->why, sizeof step->why, "no answer"));
    /* the answer in a job had no @: ILLEGAL COMMAND, the job aborted (vector Q1); the command ends there */
    if (mon_mode_question_aborted()) return end(MON_COMMAND_DONE);
    if (p->password) {
        const int i = strncmp(p->prompt, "OLD", 3) == 0 ? 0 : 1;
        if (p->answers[i]) {
            mon_password_wipe(p->answers[i], strlen(p->answers[i]));
            free(p->answers[i]);
        }
        p->answers[i] = strdup(answer);
        if (!p->answers[i]) return end(no(step->why, sizeof step->why, "no memory"));
        return change_password(p, step);
    }
    {
        /* an answer is a line GCOM read: in capitals as TCI/ETCI read it (027071B, 027170B) */
        static char caps[S3CP_LINE_MAX + 1u];
        size_t i = 0;
        for (; answer[i] && i < S3CP_LINE_MAX; i++) caps[i] = (char)s3cp_case((unsigned char)answer[i]);
        caps[i] = '\0';
        if (answer[i]) return end(no(step->why, sizeof step->why, "an answer longer than the line buffer"));
        answer = caps;
    }
    if (p->row->whole_text) {
        if (strlen(answer) >= sizeof p->params) return end(no(step->why, sizeof step->why, "an answer this long"));
        snprintf(p->params, sizeof p->params, "%s", answer);
        return whole(p, step);
    }
    if (s3cp_is_s3fs(p->row->name) && prompt_count(p->row) > 0) {
        /* 046065B: the answer is a new line in the same buffer, read from position 0 */
        if (!s3cp_line_set(&p->line, answer, mon_mode_running()))
            return end(no(step->why, sizeof step->why, "an answer longer than the line buffer"));
        return clpar_fill(p, step, true);
    }
    if (take(p, answer, true) != 0)
        return end(no(step->why, sizeof step->why, "more or longer parameters than were measured"));
    return go_on(p, step);
}

int mon_command_line(const char* line, const char* const* own, size_t own_count, ConsoleIO* console,
                     MonCommandAsk ask, void* ctx, FILE* out, MonCommandStep* step) {
    ConsoleIO* const before = mon_file_table_get_console();
    /* In a MODE job the command writes to the job's console (its terminal or output file) */
    ConsoleIO* const cmd_console = mon_mode_running() ? mon_mode_console() : console;
    mon_file_table_set_console(cmd_console);
    int r = mon_command_begin(line, own, own_count, step);
    while (r == MON_COMMAND_ASK || r == MON_COMMAND_CHECK) {
        if (r == MON_COMMAND_CHECK) {
            mon_command_password_work(step->job);
            r = mon_command_answer(NULL, step);
            continue;
        }
        mon_file_table_set_console(before);
        (void)fflush(out);
        /* In a MODE job the answer is the job's next line (mon_mode_question writes the prompt and the echo;
         * lane 2: HELP DATCL took OUTPUT FILE: from the next line) */
        char* const answer = mon_mode_running() ? mon_mode_question(step->prompt) : ask(step->prompt, step->secret, ctx);
        mon_file_table_set_console(cmd_console);
        if (!answer) {
            if (mon_mode_running()) {
                fprintf(out, "%s: not carried out (the MODE file ended before the answer; not measured)\n",
                        step->command ? step->command : "the command");
            }
            mon_command_cancel();   /* the input has ended */
            step->command = NULL;
            r = MON_COMMAND_DONE;
            break;
        }
        r = mon_command_answer(answer, step);
        mon_password_wipe(answer, strlen(answer));
        free(answer);
    }
    mon_file_table_set_console(before);
    (void)fflush(out);
    return r;
}
