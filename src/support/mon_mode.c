/* mon_mode.c - MODE, SINTRAN III's job of command lines from a file (mon_mode.h).
 *
 * A port, routine by routine, of the S3CP code of SINTRAN III VSX/500 L (L07) as carved in NDInsight
 * tools/sintran-segment-carver/versions/L-VSX-500/re/command-processor/MODE-BATCH/ (README.md and the routine
 * files named at each function). All addresses octal. The state is the command processor's:
 *
 *   B-103 BCHFL   0 no job, 2 a MODE job (1 and -1 are batch, not here)
 *   RIFIL         [B-146]+26: the file the terminal's input (file 1) comes from
 *   ROFIL         [[B-146]+12]+23: the file the terminal's output (file 1) goes to
 *   B-52, M[B-51] the MODE stack: (input, output) of every level left, 2 words a level
 *   M[145444B]    the limit on B-52: 20 words on lane 2 (vector Q5)
 *
 * A file number here is ndmonlib's; MODE_TTNO (0) stands for the own terminal (B-147 TTNO). The job file a level
 * reads stays open, as RIFIL does, until its level ends; its bytes are read once into memory when it is opened and
 * handed out one by one in file order, as MON 1 on the file gives them.
 *
 * Parts of SINTRAN III that are not carved keep what ndmonlib measured on lane 2 before this port, and are in
 * BUGS.md: the resident's MON 1 on a job file (the echo of each byte as it is in the file, the LF dropped, the end
 * of the file), where the last CR LF of the outermost job is written, the AGPAR question routine 035705B, and
 * ESCAPE in a job.
 */
#include "ndmon/mon_mode.h"

#include "ndmon/mon_parity.h"
#include "ndmon/mon_session.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The own terminal as a file of RIFIL / ROFIL (B-147 TTNO). */
#define MODE_TTNO 0
/* A file MODE closed and still holds the number of (102705B: the new input when the output does not open). */
#define MODE_CLOSED (-1)
/* The line buffer GCOM fills (144744B). Its length is not carved; a longer line stops by name. */
#define MODE_LINE_MAX 512u

/* One open job file: its bytes and how far MON 1 has read. */
typedef struct JobInput {
    int file;          /* 0: the slot is free */
    uint8_t* text;     /* the bytes as they are in the file */
    size_t len;
    size_t pos;
} JobInput;

/* The job state of one session (MonSession.mode): sintranx serves many sessions in one process, and on SINTRAN III
 * each terminal's command processor has its own B-103, RIFIL, ROFIL and MODE stack. */
typedef struct MonModeState {
    int bchfl;                              /* B-103 */
    int rifil;                              /* RIFIL */
    int rofil;                              /* ROFIL */
    int stack[MON_MODE_STACK_LIMIT];        /* M[B-51]: input, output of each level left */
    int b52;                                /* B-52: words on the stack */
    JobInput inputs[MON_MODE_STACK_LIMIT / 2 + 2];
    ConsoleIO* terminal;                    /* the own terminal (TTNO) */
    bool input_switched;                    /* MODE in a job: RIFIL set (102640B), ROFIL not yet */
    bool pushed;                            /* the MODE being carried out saved a level (102600B) */
    bool question_aborted;                  /* the answer to a question had no @: the job was aborted */
    bool at_end;                            /* the outermost job's file has ended */
    ConsoleIO console;                      /* file 1 of the job, context: this state */
    /* A batch job (B-103 = 1, mon_mode_begin_batch): its input is the batch-input file's bytes, which mon_batch.c
     * owns (read from batch_in), and its output file is mon_batch.c's too: neither is closed here. */
    JobInput batch_in;                      /* file MODE_BATCH_INPUT */
    int batch_out;                          /* 0: no batch job */
    int batch_in_number;                    /* the batch-input file's number (open, mon_batch.c's), for 143B */
    bool batch_esc_end;                     /* the job ended at two ESC (mon_mode_batch_esc_end) */
    bool batch_lone_esc;                    /* one ESC not followed by another: not measured */
} MonModeState;

/* The batch-input file of a batch job as RIFIL (its bytes are mon_batch.c's). */
#define MODE_BATCH_INPUT (-5)

/* ---- the files ---- */

static JobInput* input_of(MonModeState* m, int file) {
    if (file == MODE_BATCH_INPUT) return m->batch_in.text ? &m->batch_in : NULL;
    if (file <= 0) return NULL;
    for (size_t i = 0; i < sizeof m->inputs / sizeof m->inputs[0]; i++) {
        if (m->inputs[i].file == file) return &m->inputs[i];
    }
    return NULL;
}

/* MON 43 on a file of the job. The terminal is not closed. A job file's bytes go with it. */
static void close_file(MonModeState* m, int file) {
    if (file <= 0) return;
    if (m->batch_out > 0 && file == m->batch_out) return;   /* a batch job's output: mon_batch.c closes it */
    JobInput* in = input_of(m, file);
    if (in) {
        free(in->text);
        memset(in, 0, sizeof *in);
    }
    (void)mon_file_close(file);
}

/* One byte to ROFIL. A file gets it by MON 2 as it is; the terminal gets it without the parity bit, as ndmonlib's
 * consoles take text (whether SINTRAN III sends bit 7 to the terminal is not measured). */
static void out_byte(MonModeState* m, uint8_t b) {
    if (m->rofil == MODE_TTNO) {
        if (m->terminal && m->terminal->write_char) m->terminal->write_char(m->terminal->context, b & 0177u);
        return;
    }
    if (m->rofil < 0) return;
    OpenFileEntry* e = mon_file_table_get(m->rofil);
    if (!e) return;
    const size_t done = mon_file_host_write(e, &b, 1u);
    e->current_position += (uint32_t)done;
    mon_file_note_write(e);
}

/* What the command processor and the programs of the job write: even parity in a file (the job's output file came
 * back with even parity on lane 2, MMA). */
static void put(MonModeState* m, int ch) {
    out_byte(m, mon_parity_even_byte((uint8_t)(ch & 0177)));
}

static void put_text(MonModeState* m, const char* s) {
    for (; *s; s++) put(m, (unsigned char)*s);
}

/* ---- the console of the job (file 1 of a program the job runs: RIFIL / ROFIL, RP-P2-MONCALLS.NPL 2611-2615) ---- */

/* A program reading from a job never gets an LF and the LF is not echoed: lines ended by CR LF, by CR alone, and an
 * LF inside a line all gave the program A, B, CR (probe PRDB, mode files MR1 to MR3, nd-lang
 * docs/measurements/user-commands-and-mode-crlf-2026-12-03.md section 5). The bytes it reads have no parity bit
 * there. The end of the file ends the program's read; what the resident does then is not carved (BUGS). */
static JobInput* job_input(MonModeState* m) {
    JobInput* in = input_of(m, m->rifil);
    if (!in) return NULL;
    while (in->pos < in->len && (in->text[in->pos] & 0177u) == '\n') in->pos++;
    return in;
}

static int job_read_char(void* ctx) {
    JobInput* in = job_input(ctx);
    return in && in->pos < in->len ? (int)(in->text[in->pos++] & 0177u) : -1;
}

static int job_peek_char(void* ctx) {
    JobInput* in = job_input(ctx);
    return in && in->pos < in->len ? (int)(in->text[in->pos] & 0177u) : -1;
}

static bool job_char_available(void* ctx) {
    JobInput* in = job_input(ctx);
    return in && in->pos < in->len;
}

static int job_wait_for_input(void* ctx) {
    return job_char_available(ctx) ? 1 : 0;
}

static void job_write_char(void* ctx, int ch) {
    put(ctx, ch);
}

static bool job_is_typed(void* ctx) {
    (void)ctx;
    return false;   /* a file, not keys: 13B leaves the bytes waiting, no echo */
}

/* The state of the session being served; made the first time it is needed, NULL only when there is no memory. */
static MonModeState* state(void) {
    MonSession* s = mon_session();
    if (!s->mode) {
        MonModeState* m = calloc(1, sizeof *m);
        if (!m) return NULL;
        m->console.read_char = job_read_char;
        m->console.write_char = job_write_char;
        m->console.char_available = job_char_available;
        m->console.peek_char = job_peek_char;
        m->console.wait_for_input = job_wait_for_input;
        m->console.is_typed = job_is_typed;
        m->console.context = m;
        s->mode = m;
    }
    return s->mode;
}

/* The state when a job runs in the session being served, else NULL. */
static MonModeState* running(void) {
    MonModeState* m = mon_session()->mode;
    return m && m->bchfl != 0 ? m : NULL;
}

ConsoleIO* mon_mode_console(void) {
    MonModeState* m = state();
    return m ? &m->console : NULL;
}

bool mon_mode_running(void) {
    return running() != NULL;
}

int mon_mode_job_files(int* input, int* output) {
    const MonModeState* m = running();
    if (!m) return 0;
    if (input) *input = m->rifil == MODE_BATCH_INPUT ? m->batch_in_number : m->rifil;   /* MODE_TTNO: the terminal */
    if (output) *output = m->rofil;
    return m->bchfl;
}

void mon_mode_session_gone(MonSession* s) {
    MonModeState* m = s->mode;
    if (!m) return;
    /* The jobs end with the session: their files are closed with the session's files (mon_file_session_gone). */
    for (size_t i = 0; i < sizeof m->inputs / sizeof m->inputs[0]; i++) free(m->inputs[i].text);
    free(m);
    s->mode = NULL;
}

/* ---- the abort: JABOR 015772B, the text 067057B, the restart 050015B (ABORT-JABOR-015772.md) ---- */

/* 050057B-050110B, the MODE part of the restart after an abort: CR LF (026750B), B-103 := 0, RIFIL and ROFIL
 * closed, then every saved file of every level. A file is closed once here; on SINTRAN III a second MON 43 on it
 * answers an error the restart passes over. */
static void restart_after_abort(MonModeState* m) {
    int closed[MON_MODE_STACK_LIMIT + 2];
    int n = 0;
    put_text(m, "\r\n");                                    /* 050057B */
    m->bchfl = 0;                                           /* 050060B */
    closed[n++] = m->rifil;
    closed[n++] = m->rofil;
    while (m->b52 > 0) {                                    /* 050073B */
        m->b52 -= 2;
        closed[n++] = m->stack[m->b52];
        closed[n++] = m->stack[m->b52 + 1];
    }
    for (int i = 0; i < n; i++) {
        bool seen = false;
        for (int k = 0; k < i; k++) seen |= closed[k] == closed[i];
        if (!seen) close_file(m, closed[i]);
    }
    m->rifil = MODE_TTNO;                                   /* 050061B-050072B: RIFIL, ROFIL := 0 */
    m->rofil = MODE_TTNO;
    m->input_switched = false;
    m->at_end = false;
}

/* JABOR 015772B: at the terminal (B-103 = 0) a plain error return; in a MODE job 067057B prints
 * "$ *** BATCH JOB ABORTED ***$" to the ROFIL of the moment, then the restart ends every level at once. */
static void jabor(MonModeState* m) {
    if (!m || m->bchfl == 0) return;                        /* 015775B -> TOUS */
    put_text(m, "\r\n *** BATCH JOB ABORTED ***\r\n");      /* 067061B, text 031054B ($ is CR LF) */
    restart_after_abort(m);                                 /* 067066B -> TOUS -> 050015B */
}

void mon_mode_abort(void) {
    jabor(running());
}

/* ESCAPE in a job (HOLD 40,2 in a MODE job on lane 2, nd-lang docs/measurements/hold-2026-12-09.md): the job ended
 * with the restart's CR LF and no BATCH JOB ABORTED text. */
void mon_mode_escape(void) {
    MonModeState* m = running();
    if (m) restart_after_abort(m);
}

int mon_mode_depth(void) {
    const MonModeState* m = running();
    return m ? m->b52 / 2 : 0;
}

/* The ILLEGAL COMMAND printer 066755B: "$ILLEGAL COMMAND" (031073B), then JABOR. */
static void illegal_command(MonModeState* m) {
    put_text(m, "\r\nILLEGAL COMMAND");
    jabor(m);
}

/* ---- the end of a level: NWBPA 042452B (NWBPA-042452.md) ---- */

/* Pops the top level: a file an outer level still uses is not closed (042476B-042522B), the level's own input and
 * output are (042523B), and the saved pair comes back (042533B-042541B). Prints nothing (vector Q2). */
static void nwbpa(MonModeState* m) {
    m->b52 -= 2;                                            /* 042473B */
    int rifil = m->rifil, rofil = m->rofil;
    for (int i = m->b52; i >= 0; i -= 2) {                  /* 042476B */
        if (m->stack[i] == rifil || m->stack[i + 1] == rifil) rifil = MODE_TTNO;
        if (m->stack[i] == rofil || m->stack[i + 1] == rofil) rofil = MODE_TTNO;
    }
    close_file(m, rifil);                                   /* 042523B */
    if (rofil != rifil) close_file(m, rofil);
    m->rifil = m->stack[m->b52];                            /* 042535B */
    m->rofil = m->stack[m->b52 + 1];
}

/* ---- reading the job: TCI 027032B and GCOM 035567B (TCI-027032.md, GCOM-035567.md) ---- */

/* One character of the job, as TCI 027032B takes it by MON 1 on file 1 (= RIFIL). The monitor's part, not carved,
 * kept as measured on lane 2: an LF never reaches the command processor and is not echoed (MMG), each other byte is
 * echoed to ROFIL as it is in the file (vector Q4: a bare CR came back as 015B without parity), and at the end of an
 * inner level's file the level ends (NWBPA) and the reading goes on in the outer file (MP6: the answer to OUTPUT
 * FILE: came from the outer file after the empty inner one). -1: the outermost file has ended. */
static int tci(MonModeState* m) {
    for (;;) {
        JobInput* in = input_of(m, m->rifil);
        if (!in || in->pos >= in->len) {
            if (m->b52 > 0) {
                nwbpa(m);
                continue;
            }
            m->at_end = true;
            return -1;
        }
        const uint8_t b = in->text[in->pos++];
        if ((b & 0177u) == '\n') continue;                  /* dropped by the monitor (not carved) */
        if (m->bchfl == 1 && m->rifil == MODE_BATCH_INPUT && (b & 0177u) == 033u) {
            /* Two ESC end a batch job (Batch Guide); nothing of them is written to the output, and the next @ENTER in
             * the same file is a job of its own with the same output file (lane 2, BJ1: "@CC NOT RUN\r" ESC ESC
             * "@ENTER SYSTEM,,,\r@CC JOB TWO\r" ESC ESC gave two jobs in BO1; nd-lang
             * docs/measurements/batch-jobs-2026-12-09.md). One ESC alone was not measured. */
            if (in->pos < in->len && (in->text[in->pos] & 0177u) == 033u) {
                in->pos++;
                m->batch_esc_end = true;
            } else {
                m->batch_lone_esc = true;
            }
            m->at_end = true;
            return -1;
        }
        out_byte(m, b);                                     /* the monitor's echo, as in the file */
        int c = b & 0177;                                   /* 027065B: AND 177B */
        if (c >= 0141 && c <= 0175) c -= 040;               /* 027071B-027077B: a-z { | } to A-Z [ \ ] */
        if (c == '\r') put_text(m, "\r\n");                 /* 027103B: 026750B writes CR LF */
        return c;
    }
}

typedef enum { GCOM_LINE, GCOM_END, GCOM_TOO_LONG } GcomResult;

/* GCOM 035567B in a job (B-103 != 0): CRs and spaces before the line are passed over, across lines (035613B-
 * 035622B); the first other character is kept aside (B-200); the rest of the line to its CR goes to the buffer with
 * TAB made a space (035624B-035635B). The CR is not put in `line`. *first gets the first character. */
static GcomResult gcom(MonModeState* m, char* line, size_t max, int* first) {
    size_t n = 0;
    bool too_long = false;
    int c;
    do c = tci(m);
    while (c == '\r' || c == ' ');
    if (c < 0) return GCOM_END;
    *first = c;                                             /* 035623B */
    for (;;) {
        c = tci(m);
        if (c < 0) return GCOM_END;                         /* the file ended inside the line: not run (MMF) */
        if (c == '\t') c = ' ';                             /* 035625B-035630B */
        if (c == '\r') break;                               /* 035632B */
        if (n + 1u < max) line[n++] = (char)c;
        else too_long = true;
    }
    line[n] = '\0';
    return too_long ? GCOM_TOO_LONG : GCOM_LINE;
}

/* ---- MODE 102555B (MODE-102555.md) ---- */

int mon_mode_enter(void) {
    MonModeState* m = state();
    if (!m) return -1;
    if (m->bchfl == 0) {
        m->terminal = mon_file_table_get_console();         /* the terminal the job belongs to */
        m->b52 = 0;
        m->rifil = MODE_TTNO;
        m->rofil = MODE_TTNO;
        m->at_end = false;
    }
    m->input_switched = false;
    m->pushed = false;
    m->question_aborted = false;
    if (m->b52 >= MON_MODE_STACK_LIMIT) {                   /* 102560B-102566B */
        put_text(m, "\r\n MODE STACK OVERFLOW");            /* 102510B "$ MODE STACK OVERFLOW" */
        jabor(m);
        return 1;
    }
    if (m->bchfl != 0) {                                    /* 102567B-102602B: push the level we leave */
        m->stack[m->b52] = m->rifil;
        m->stack[m->b52 + 1] = m->rofil;
        m->b52 += 2;
        m->pushed = true;
    }
    return 0;
}

void mon_mode_undo(void) {
    MonModeState* m = mon_session()->mode;
    if (!m) return;
    /* Not SINTRAN III: a MODE that ndmonlib stops by name (a form not measured) is taken back, so the job around it
     * goes on as it was. Its new input is closed unless a level uses it. */
    if (m->input_switched && m->rifil > 0 && m->rifil != m->rofil) {
        bool used = false;
        for (int i = 0; i < m->b52; i++) used |= m->stack[i] == m->rifil;
        if (!used) close_file(m, m->rifil);
    }
    if (m->pushed) {
        m->b52 -= 2;
        m->rifil = m->stack[m->b52];
        m->rofil = m->stack[m->b52 + 1];
    } else if (m->bchfl == 0) {
        m->rifil = MODE_TTNO;
        m->rofil = MODE_TTNO;
    }
    m->input_switched = false;
    m->pushed = false;
}

int mon_mode_set_input(int file, char* why, size_t why_max) {
    MonModeState* m = state();
    if (!m) return -1;
    int in;
    if (file == MON_MODE_EMPTY) {
        in = m->bchfl != 0 ? m->rifil : MODE_TTNO;          /* 102631B-102636B */
    } else {
        in = file;
        if (!input_of(m, file)) {
            /* the bytes of the file, read once; the file stays open as RIFIL (MON 1 reads it on) */
            OpenFileEntry* e = mon_file_table_get(file);
            uint32_t size = 0;
            JobInput* slot = NULL;
            for (size_t i = 0; i < sizeof m->inputs / sizeof m->inputs[0] && !slot; i++) {
                if (m->inputs[i].file == 0) slot = &m->inputs[i];
            }
            if (!e || !slot || mon_file_size(e, &size) != 0) {
                if (why && why_max) snprintf(why, why_max, "the MODE file cannot be read");
                return -1;
            }
            uint8_t* text = malloc(size ? size : 1u);
            if (!text) {
                if (why && why_max) snprintf(why, why_max, "no memory for the MODE file");
                return -1;
            }
            slot->file = file;
            slot->text = text;
            slot->len = size ? mon_file_host_read(e, text, size) : 0u;
            slot->pos = 0;
        }
    }
    if (in > 0) mon_file_table_mark_job_file(in);            /* the command processor's file, not a program's */
    m->rifil = in;                                          /* 102640B: the input is switched HERE */
    m->input_switched = true;
    return 0;
}

static void set_output(int file, bool from_program);

void mon_mode_set_output(int file) {
    set_output(file, false);
}

/* MODE through 70B from an ND-100 program: the same 102660B-102677B, but the output file begins with no empty line.
 * Lane 2 (nd-lang probe MPDA, docs/measurements/lane-b-round11-2026-12-14.md section 1): after 70B
 * "MODE QMD1:MODE,QMO1:TEMP" the file began with what the program wrote next on its file 1. */
void mon_mode_set_output_from_program(int file) {
    set_output(file, true);
}

static void set_output(int file, bool from_program) {
    MonModeState* m = state();
    if (!m) return;
    int out;
    if (file == MON_MODE_EMPTY) out = m->bchfl != 0 ? m->rofil : MODE_TTNO;   /* 102660B-102666B */
    else if (file == MON_MODE_TERMINAL) out = MODE_TTNO;   /* 102540B: file 1 in a MODE job is TTNO */
    else out = file;
    if (out > 0) mon_file_table_mark_job_file(out);          /* the command processor's file, not a program's */
    m->rofil = out;                                         /* 102671B */
    m->pushed = false;
    if (m->bchfl == 0) m->bchfl = 2;                        /* 102674B-102677B */
    m->input_switched = false;
    /* The job begins with an empty line, in the new output: an empty file gave CR LF CR LF (MMI), an inner MODE one
     * CR LF after its line (vector Q2). Which routine writes it is not carved. Through 70B it was not written (MPDA). */
    if (!from_program) put_text(m, "\r\n");
}

void mon_mode_output_failed(void) {
    MonModeState* m = state();
    if (!m) return;
    /* 102705B-102710B: MON 43 on the NEW input; RIFIL keeps the closed number until the abort unwinds it */
    if (m->rifil > 0) {
        close_file(m, m->rifil);
        m->rifil = MODE_CLOSED;
    }
    m->input_switched = false;
    if (m->bchfl == 0) m->rifil = MODE_TTNO;   /* at the terminal no job was begun */
}

bool mon_mode_input_switched(void) {
    const MonModeState* m = mon_session()->mode;
    return m && m->input_switched;
}

bool mon_mode_question_aborted(void) {
    MonModeState* m = mon_session()->mode;
    if (!m || !m->question_aborted) return false;
    m->question_aborted = false;
    return true;
}

int mon_mode_begin(int input_file, int output_file, char* why, size_t why_max) {
    if (mon_session()->mode_job_started && mon_session()->batch_echo_mask != 0u)
    {
        /* A job before this one left a 325B BatchModeEcho mask; whether a new job starts it at 0 again was not
         * measured (the first job did start at 0: probe Q325, mon_325B_BatchModeEcho.c, BUGS.md M115) */
        (void)mon_file_close(input_file);
        if (output_file > 0) (void)mon_file_close(output_file);
        if (why && why_max) snprintf(why, why_max, "a MODE job after BatchModeEcho (325B) set echo bits is not built");
        return -1;
    }
    const int r = mon_mode_enter();
    if (r != 0) {
        (void)mon_file_close(input_file);
        if (output_file > 0) (void)mon_file_close(output_file);
        if (r < 0 && why && why_max) snprintf(why, why_max, "no memory for a MODE job");
        return -1;
    }
    if (mon_mode_set_input(input_file, why, why_max) != 0) {
        (void)mon_file_close(input_file);
        return -1;
    }
    mon_mode_set_output(output_file == 0 ? MON_MODE_TERMINAL : output_file);
    mon_session()->mode_job_started = true; /* 325B: the job's mask starts at 0 (probe Q325) */
    mon_session()->batch_echo_mask = 0u;
    mon_session()->echo_job_batch = false;
    return 0;
}

/* ---- the command loop's side ---- */

MonModeNext mon_mode_next(char* line, size_t max, char* why, size_t why_max) {
    MonModeState* m = running();
    char text[MODE_LINE_MAX];
    int first = 0;
    if (!m || m->at_end) return MON_MODE_END;
    for (;;) {
        const GcomResult r = gcom(m, text, sizeof text, &first);
        if (r == GCOM_END && m->batch_lone_esc) {
            if (why && why_max) snprintf(why, why_max, "one ESC alone in a batch job (not measured)");
            return MON_MODE_STOP;
        }
        if (r == GCOM_END) return MON_MODE_END;
        if (first != '@') {                                 /* 035636B-035641B */
            illegal_command(m);
            return MON_MODE_END;
        }
        if (r == GCOM_TOO_LONG) {
            if (why && why_max) snprintf(why, why_max, "a MODE line longer than %u characters", MODE_LINE_MAX - 1u);
            return MON_MODE_STOP;
        }
        /* SINCO's rule, as lane 2 showed it (MMA): "@" alone and "@ DATCL" print an empty line and run nothing. A second
         * @ the same: "@@@@@@@@", "@@  Install NOTIS-DRAW graphic editor" and "@@        DUMP NOTIS-BG DEFINITION
         * PROGRAM      @@" (the NOTIS load mode files' banners) each printed the line and an empty line (run MDA, nd-lang
         * docs/measurements/notis-load-lines-lane2-2026-12-13.md); "@new system" ran NEW as a program name. */
        if (text[0] == '\0' || text[0] == ' ' || text[0] == '@') {
            put_text(m, "\r\n");
            continue;
        }
        if (strlen(text) + 1u > max) {
            if (why && why_max) snprintf(why, why_max, "a MODE line longer than the shell's buffer");
            return MON_MODE_STOP;
        }
        memcpy(line, text, strlen(text) + 1u);
        return MON_MODE_RUN;
    }
}

char* mon_mode_question(const char* prompt) {
    MonModeState* m = running();
    char text[MODE_LINE_MAX];
    int first = 0;
    if (!m) return NULL;
    put_text(m, prompt);
    /* The answer is a command line of the job, read by GCOM (vector Q1; AGPAR 035705B itself is not walked) */
    const GcomResult r = gcom(m, text, sizeof text, &first);
    if (r == GCOM_END) return NULL;                         /* the job ended before an answer: not measured */
    if (first != '@') {
        illegal_command(m);
        m->question_aborted = true;
        return calloc(1, 1);
    }
    if (r == GCOM_TOO_LONG) return NULL;
    /* the @ is not part of the answer: "OUTPUT FILE: @CC P3 END" answered NO SUCH FILE NAME (MP3, MP6) */
    const size_t n = strlen(text);
    char* answer = malloc(n + 1u);
    if (answer) memcpy(answer, text, n + 1u);
    return answer;
}

int mon_mode_program_line(char* line, size_t max, char* why, size_t why_max) {
    MonModeState* m = running();
    if (!m || max == 0u) return 0;
    JobInput* in = input_of(m, m->rifil);
    if (!in) return 0;
    size_t n = 0, at = in->pos;
    while (at < in->len) {
        const uint8_t c = in->text[at++] & 0177u;
        if (c == '\r') {
            line[n] = '\0';
            in->pos = at;
            put_text(m, line);
            put_text(m, "\r\n");
            return 1;
        }
        if (c == '\n') continue;
        if (n + 1u >= max) {
            snprintf(why, why_max, "a job line longer than %zu characters for a program", max - 1u);
            return -1;
        }
        line[n++] = (char)c;
    }
    return 0;
}

void mon_mode_end(void) {
    MonModeState* m = running();
    if (!m) return;
    if (!m->at_end && m->b52 > 0) {
        nwbpa(m);   /* a shell stopped an inner level by name: the outer job goes on */
        return;
    }
    /* The outermost job has ended. Its last CR LF (MMI) is written by a part of SINTRAN III that is not carved
     * (NWBPA's 042544B is not decoded); then its files are closed and there is no job any more. */
    const bool whole_file =
        m->at_end && m->bchfl != 1; /* a MODE job that read its file to the end */
    put_text(m, "\r\n");
    close_file(m, m->rifil);
    if (m->rofil != m->rifil) close_file(m, m->rofil);
    m->rifil = MODE_TTNO;
    m->rofil = MODE_TTNO;
    m->bchfl = 0;
    m->at_end = false;
    /* With a termination defined and handling enabled, the commands ran on the terminal after the job's last line
     * (lane 2: probe MTRX and command file TRM3, termination-handling-lane2-2026-12-20.md section 7) */
    if (whole_file && mon_system()->term_count != 0u && mon_session()->bg_term != 0u)
    {
        mon_session()->term_run = 1u;
        mon_session()->term_run_at = 0u;
    }
}

void mon_mode_termination_user_break(void)
{
    /* ESCAPE in a waiting program with user break enabled: the commands ran straight after USER BREAK AT (lane 2,
     * command file TRM2, section 5) */
    if (mon_system()->term_count != 0u && (mon_session()->bg_term & 1u) != 0u)
    {
        mon_session()->term_run = 2u;
        mon_session()->term_run_at = 0u;
    }
}

bool mon_mode_termination_waiting(void)
{
    return mon_session()->term_run != 0u;
}

int mon_mode_termination_next(char *line, size_t max, char *why, size_t why_max)
{
    MonSession *const s = mon_session();
    const MonSystem *const sys = mon_system();
    if (s->term_run == 0u)
        return 0;
    /* Measured at a job's end only with both flags on (ENABLE-TERMINATION-HANDLING,B,,, in the job itself) */
    if (s->term_run == 1u && s->bg_term != 3u)
    {
        s->term_run = 0u;
        snprintf(why, why_max,
                 "termination commands after a MODE job with only one of user break and fatal "
                 "error enabled: not measured");
        return -1;
    }
    if (s->term_run_at >= sys->term_count || strlen(sys->term_commands[s->term_run_at]) >= max)
    {
        const bool too_long = s->term_run_at < sys->term_count;
        s->term_run = 0u;
        if (!too_long)
            return 0;
        snprintf(why, why_max, "a termination command longer than the line");
        return -1;
    }
    snprintf(line, max, "%s", sys->term_commands[s->term_run_at]);
    s->term_run_at++;
    return 1;
}

/* ---- a batch job: B-103 = 1 (mon_batch.c) ---- */

int mon_mode_begin_batch(uint8_t* text, size_t len, size_t pos, int input_file, int output_file) {
    MonModeState* m = state();
    if (!m || m->bchfl != 0 || output_file <= 0 || input_file <= 0) return -1;
    mon_session()->mode_job_started = true; /* 325B in or after a batch job: not measured */
    mon_session()->echo_job_batch = true;
    /* A batch process has no terminal; TTNO in its job is not measured, so the session's console stands in. */
    m->terminal = mon_file_table_get_console();
    m->b52 = 0;
    m->batch_in.file = MODE_BATCH_INPUT;
    m->batch_in.text = text;
    m->batch_in.len = len;
    m->batch_in.pos = pos;
    m->batch_out = output_file;
    m->batch_in_number = input_file;
    m->batch_esc_end = false;
    m->batch_lone_esc = false;
    mon_file_table_mark_job_file(output_file);
    mon_file_table_mark_job_file(input_file);   /* open while the job runs: 43B -1 and a program's end keep it */
    m->rifil = MODE_BATCH_INPUT;
    m->rofil = output_file;
    m->input_switched = false;
    m->pushed = false;
    m->question_aborted = false;
    m->at_end = false;
    /* B-103 := 1 (the batch log-in, 061721B; ITEM5-BATCH.md). No empty line here: after the batch heading the first
     * line's echo follows at once (lane 2, BO1: "MINUTES\r\n\f\r\n@CC BJ1 START"). */
    m->bchfl = 1;
    return 0;
}

size_t mon_mode_batch_pos(void) {
    const MonModeState* m = mon_session()->mode;
    return m ? m->batch_in.pos : 0u;
}

bool mon_mode_batch_esc_end(void) {
    const MonModeState* m = mon_session()->mode;
    return m && m->batch_esc_end;
}

void mon_mode_batch_forget(void) {
    MonModeState* m = mon_session()->mode;
    if (!m) return;
    memset(&m->batch_in, 0, sizeof m->batch_in);
    m->batch_out = 0;
    m->batch_esc_end = false;
    m->batch_lone_esc = false;
}

bool mon_mode_in_batch(void) {
    const MonModeState* m = running();
    return m && m->bchfl == 1;
}

void mon_mode_illegal_command(void) {
    MonModeState* m = running();
    if (m) illegal_command(m);
}

int mon_mode_shell_next(char* line, size_t max, ConsoleIO* console_after, FILE* out)
{
    char why[300];
    while (mon_mode_running())
    {
        mon_file_table_set_console(mon_mode_console());
        const MonModeNext k = mon_mode_next(line, max, why, sizeof why);
        if (k == MON_MODE_RUN)
        {
            return 1;
        }
        if (k == MON_MODE_STOP)
        {
            fprintf(out, "MODE: not carried out (%s)\n", why);
        }
        mon_mode_end(); /* this job; a MODE that started it from its own job goes on */
    }
    if (console_after != NULL)
    {
        mon_file_table_set_console(console_after);
    }
    /* the termination commands, on the terminal, after the last job */
    const int t = mon_mode_termination_next(line, max, why, sizeof why);
    if (t < 0)
    {
        fprintf(out, "termination commands: not carried out (%s)\n", why);
    }
    return t == 1 ? 1 : 0;
}
