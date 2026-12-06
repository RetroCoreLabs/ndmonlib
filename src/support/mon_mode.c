/* mon_mode.c - MODE, SINTRAN III's batch job of command lines from a file (mon_mode.h).
 *
 * Every rule here was measured on lane 2, SINTRAN III VSX/500 L on nd100x with its ND-5000, with
 * each job's output written to a file so the bytes came back exactly (nd-lang
 * docs/measurements/sintran-command-lines-2026-12-02.md section 3; mode files MMA to MML):
 *
 *   - A job begins with an empty line and ends with one: an empty file gave CR LF CR LF.
 *   - Each line is echoed as it stands with the LF bytes left out, then its CR, then CR LF:
 *     "@CC A" gave "@CC A\r\r\n", an empty line "\r\r\n", "   @DATCL" "   @DATCL\r\r\n". LF ends
 *     no line: lines ended by LF alone were one line, echoed without the LFs ("@CC G@DATCL").
 *   - A last line with no CR is echoed and not run, with no line end of its own ("@DATCL" then
 *     the job's last CR LF).
 *   - An empty line is passed over. "@" alone and a space after the @ ("@ DATCL") print an empty
 *     line and run nothing. Spaces before the @ are allowed.
 *   - A line without @: an empty line, ILLEGAL COMMAND, " *** BATCH JOB ABORTED ***", and the job
 *     ends (the empty line it ends with follows). Jobs around it end too.
 *   - What a command prints goes where the job's output goes; an error of a command does not
 *     stop the job.
 */
#include "ndmon/mon_mode.h"

#include "ndmon/mon_parity.h"
#include "ndmon/mon_session.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct ModeJob {
    uint8_t* text;     /* the input file, bit 7 cleared */
    size_t len;
    size_t pos;
    int out_file;      /* 0: the terminal */
    uint8_t* out;      /* what goes to the output file, written at the end */
    size_t out_len;
    size_t out_max;
    ConsoleIO* terminal;
} ModeJob;

/* The jobs of one session. Each session has its own (MonSession.mode): sintranx serves many
 * sessions in one process, and a job at one terminal must not take the lines or the questions of
 * another, as on SINTRAN III, where a batch job belongs to its terminal's background program. */
typedef struct MonModeState {
    ModeJob jobs[MON_MODE_DEPTH_MAX];
    int depth;
    bool aborted;
    ConsoleIO console;   /* the console of the innermost job, context: this state */
} MonModeState;

static void put(MonModeState* m, int ch);

/* ---- The console of the innermost job ---- */

/* A program reading from a job never gets an LF and the LF is not echoed: lines ended by CR LF, by
 * CR alone, and an LF inside a line all gave the program A, B, CR (probe PRDB, mode files MR1 to MR3,
 * docs/measurements/user-commands-and-mode-crlf-2026-12-03.md section 5). The bytes it does read are
 * echoed by the terminal driver step as typed bytes are (mon_terminal_input.c), into the job's
 * output. */
static void job_pass_lf(ModeJob* j) {
    while (j->pos < j->len && j->text[j->pos] == '\n') j->pos++;
}

static int job_read_char(void* ctx) {
    MonModeState* m = ctx;
    ModeJob* j = &m->jobs[m->depth - 1];
    job_pass_lf(j);
    return j->pos < j->len ? (int)j->text[j->pos++] : -1;    /* the end of the file ends a program's read */
}

static int job_peek_char(void* ctx) {
    MonModeState* m = ctx;
    ModeJob* j = &m->jobs[m->depth - 1];
    job_pass_lf(j);
    return j->pos < j->len ? (int)j->text[j->pos] : -1;
}

static bool job_char_available(void* ctx) {
    MonModeState* m = ctx;
    ModeJob* j = &m->jobs[m->depth - 1];
    job_pass_lf(j);
    return j->pos < j->len;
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

/* The state of the session being served; made the first time it is needed, NULL only when there
 * is no memory. */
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

ConsoleIO* mon_mode_console(void) {
    MonModeState* m = state();
    return m ? &m->console : NULL;
}

bool mon_mode_running(void) {
    const MonModeState* m = mon_session()->mode;
    return m && m->depth > 0;
}

void mon_mode_session_gone(MonSession* s) {
    MonModeState* m = s->mode;
    if (!m) return;
    /* The jobs end with the session: their output files are closed with the session's files
     * (mon_file_session_gone); the bytes not yet written go, as with a terminal that is gone. */
    for (int i = 0; i < m->depth; i++) {
        free(m->jobs[i].text);
        free(m->jobs[i].out);
    }
    free(m);
    s->mode = NULL;
}

/* One byte of output of the innermost job. */
static void put(MonModeState* m, int ch) {
    ModeJob* j = &m->jobs[m->depth - 1];
    if (j->out_file == 0) {
        if (j->terminal && j->terminal->write_char) j->terminal->write_char(j->terminal->context, ch);
        return;
    }
    if (j->out_len == j->out_max) {
        const size_t want = j->out_max ? 2u * j->out_max : 4096u;
        uint8_t* more = realloc(j->out, want);
        if (!more) return;   /* the output is cut; mon_mode_end writes what there is */
        j->out = more;
        j->out_max = want;
    }
    j->out[j->out_len++] = (uint8_t)ch;
}

static void put_text(MonModeState* m, const char* s) {
    for (; *s; s++) put(m, (unsigned char)*s);
}

/* ---- The job ---- */

int mon_mode_begin(int input_file, int output_file, char* why, size_t why_max) {
    MonModeState* m = state();
    if (!m) {
        if (why && why_max) snprintf(why, why_max, "no memory for a MODE job");
        (void)mon_file_close(input_file);
        return -1;
    }
    OpenFileEntry* in = mon_file_table_get(input_file);
    uint32_t size = 0;
    if (m->depth >= MON_MODE_DEPTH_MAX) {
        if (why && why_max) snprintf(why, why_max, "MODE nested deeper than %d (not measured)", MON_MODE_DEPTH_MAX);
        (void)mon_file_close(input_file);
        return -1;
    }
    if (!in || mon_file_size(in, &size) != 0) {
        if (why && why_max) snprintf(why, why_max, "the MODE file cannot be read");
        (void)mon_file_close(input_file);
        return -1;
    }
    uint8_t* text = malloc(size ? size : 1u);
    if (!text) {
        if (why && why_max) snprintf(why, why_max, "no memory for the MODE file");
        (void)mon_file_close(input_file);
        return -1;
    }
    const size_t got = size ? mon_file_host_read(in, text, size) : 0u;
    (void)mon_file_close(input_file);
    for (size_t i = 0; i < got; i++) text[i] &= 0177u;   /* SINTRAN's text files have even parity */
    ModeJob* j = &m->jobs[m->depth];
    memset(j, 0, sizeof *j);
    j->text = text;
    j->len = got;
    j->out_file = output_file;
    /* TERMINAL in a job inside a job is the terminal, not the outer job's file ("its output to
     * the terminal or a file of its own", section 3) */
    j->terminal = m->depth > 0 ? m->jobs[m->depth - 1].terminal : mon_file_table_get_console();
    m->depth++;
    put_text(m, "\r\n");
    return 0;
}

MonModeNext mon_mode_next(char* line, size_t max, char* why, size_t why_max) {
    MonModeState* m = mon_session()->mode;
    if (!m || m->depth == 0) return MON_MODE_END;
    ModeJob* j = &m->jobs[m->depth - 1];
    char text[512];
    size_t n = 0;
    bool ended = false;
    (void)why;
    (void)why_max;
    while (!m->aborted && j->pos < j->len) {
        n = 0;
        ended = false;
        while (j->pos < j->len) {
            const uint8_t c = j->text[j->pos++];
            if (c == '\r') {
                ended = true;
                break;
            }
            if (c == '\n') continue;          /* left out, also of the echo */
            if (n < sizeof text - 1u) text[n++] = (char)c;
        }
        text[n] = '\0';
        put_text(m, text);
        if (!ended) break;                    /* a last line with no CR: echoed, not run */
        put_text(m, "\r\r\n");
        size_t at = 0;
        while (text[at] == ' ') at++;
        if (n == 0) continue;                 /* an empty line */
        if (text[at] == '\0') {
            if (why && why_max) snprintf(why, why_max, "a MODE line of spaces only (not measured)");
            return MON_MODE_STOP;
        }
        if (text[at] != '@') {
            put_text(m, "\r\nILLEGAL COMMAND\r\n");
            mon_mode_abort();
            break;
        }
        at++;
        if (text[at] == '\0' || text[at] == ' ') {   /* "@" alone, "@ DATCL" */
            put_text(m, "\r\n");
            continue;
        }
        snprintf(line, max, "%s", text + at);
        return MON_MODE_RUN;
    }
    return MON_MODE_END;
}

char* mon_mode_question(const char* prompt) {
    MonModeState* m = mon_session()->mode;
    if (!m || m->depth == 0) return NULL;
    ModeJob* j = &m->jobs[m->depth - 1];
    char text[512];
    size_t n = 0;
    put_text(m, prompt);
    while (j->pos < j->len) {
        const uint8_t c = j->text[j->pos++];
        if (c == '\r') {
            text[n] = '\0';
            put_text(m, text);
            put_text(m, "\r\r\n");
            char* answer = malloc(n + 1u);
            if (answer) memcpy(answer, text, n + 1u);
            return answer;
        }
        if (c != '\n' && n < sizeof text - 1u) text[n++] = (char)c;
    }
    return NULL;
}

int mon_mode_program_line(char* line, size_t max, char* why, size_t why_max) {
    MonModeState* m = mon_session()->mode;
    if (!m || m->depth == 0 || max == 0u) return 0;
    ModeJob* j = &m->jobs[m->depth - 1];
    if (j->out_file != 0) {
        snprintf(why, why_max, "a program reading the lines of a job with an output file (not measured)");
        return -1;
    }
    size_t n = 0, at = j->pos;
    while (at < j->len) {
        const uint8_t c = j->text[at++];
        if (c == '\r') {
            line[n] = '\0';
            j->pos = at;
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

void mon_mode_abort(void) {
    MonModeState* m = mon_session()->mode;
    if (!m) return;
    if (m->depth > 0 && !m->aborted) put_text(m, " *** BATCH JOB ABORTED ***\r\n");
    m->aborted = true;
}

void mon_mode_end(void) {
    MonModeState* m = mon_session()->mode;
    if (!m) return;
    if (m->depth == 0) return;
    ModeJob* j = &m->jobs[m->depth - 1];
    put_text(m, "\r\n");
    if (j->out_file) {
        OpenFileEntry* e = mon_file_table_get(j->out_file);
        if (e && j->out_len) {
            (void)mon_parity_add_buf(j->out, j->out_len);     /* the output file has even parity */
            const size_t done = mon_file_host_write(e, j->out, j->out_len);
            e->current_position += (uint32_t)done;
            mon_file_note_write(e);
        }
        (void)mon_file_close(j->out_file);
    }
    free(j->text);
    free(j->out);
    memset(j, 0, sizeof *j);
    m->depth--;
    if (m->depth == 0) m->aborted = false;
}
