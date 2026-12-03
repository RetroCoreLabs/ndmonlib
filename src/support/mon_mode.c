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

static ModeJob jobs[MON_MODE_DEPTH_MAX];
static int depth;
static bool aborted;

static void put(int ch);

/* ---- The console of the innermost job ---- */

static int job_read_char(void* ctx) {
    (void)ctx;
    ModeJob* j = &jobs[depth - 1];
    return j->pos < j->len ? (int)j->text[j->pos++] : -1;    /* the end of the file ends a program's read */
}

static int job_peek_char(void* ctx) {
    (void)ctx;
    const ModeJob* j = &jobs[depth - 1];
    return j->pos < j->len ? (int)j->text[j->pos] : -1;
}

static bool job_char_available(void* ctx) {
    (void)ctx;
    return jobs[depth - 1].pos < jobs[depth - 1].len;
}

static int job_wait_for_input(void* ctx) {
    return job_char_available(ctx) ? 1 : 0;
}

static void job_write_char(void* ctx, int ch) {
    (void)ctx;
    put(ch);
}

static bool job_is_typed(void* ctx) {
    (void)ctx;
    return false;   /* a file, not keys: 13B leaves the bytes waiting, no echo */
}

static ConsoleIO job_console = {
    .read_char = job_read_char,
    .write_char = job_write_char,
    .char_available = job_char_available,
    .peek_char = job_peek_char,
    .wait_for_input = job_wait_for_input,
    .is_typed = job_is_typed,
};

ConsoleIO* mon_mode_console(void) {
    return &job_console;
}

bool mon_mode_running(void) {
    return depth > 0;
}

/* One byte of output of the innermost job. */
static void put(int ch) {
    ModeJob* j = &jobs[depth - 1];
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

static void put_text(const char* s) {
    for (; *s; s++) put((unsigned char)*s);
}

/* ---- The job ---- */

int mon_mode_begin(int input_file, int output_file, char* why, size_t why_max) {
    OpenFileEntry* in = mon_file_table_get(input_file);
    uint32_t size = 0;
    if (depth >= MON_MODE_DEPTH_MAX) {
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
    ModeJob* j = &jobs[depth];
    memset(j, 0, sizeof *j);
    j->text = text;
    j->len = got;
    j->out_file = output_file;
    /* TERMINAL in a job inside a job is the terminal, not the outer job's file ("its output to
     * the terminal or a file of its own", section 3) */
    j->terminal = depth > 0 ? jobs[depth - 1].terminal : mon_file_table_get_console();
    depth++;
    put_text("\r\n");
    return 0;
}

MonModeNext mon_mode_next(char* line, size_t max, char* why, size_t why_max) {
    ModeJob* j = &jobs[depth - 1];
    char text[512];
    size_t n = 0;
    bool ended = false;
    (void)why;
    (void)why_max;
    while (!aborted && j->pos < j->len) {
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
        put_text(text);
        if (!ended) break;                    /* a last line with no CR: echoed, not run */
        put_text("\r\r\n");
        size_t at = 0;
        while (text[at] == ' ') at++;
        if (n == 0) continue;                 /* an empty line */
        if (text[at] == '\0') {
            if (why && why_max) snprintf(why, why_max, "a MODE line of spaces only (not measured)");
            return MON_MODE_STOP;
        }
        if (text[at] != '@') {
            put_text("\r\nILLEGAL COMMAND\r\n");
            mon_mode_abort();
            break;
        }
        at++;
        if (text[at] == '\0' || text[at] == ' ') {   /* "@" alone, "@ DATCL" */
            put_text("\r\n");
            continue;
        }
        snprintf(line, max, "%s", text + at);
        return MON_MODE_RUN;
    }
    return MON_MODE_END;
}

char* mon_mode_question(const char* prompt) {
    ModeJob* j = &jobs[depth - 1];
    char text[512];
    size_t n = 0;
    put_text(prompt);
    while (j->pos < j->len) {
        const uint8_t c = j->text[j->pos++];
        if (c == '\r') {
            text[n] = '\0';
            put_text(text);
            put_text("\r\r\n");
            char* answer = malloc(n + 1u);
            if (answer) memcpy(answer, text, n + 1u);
            return answer;
        }
        if (c != '\n' && n < sizeof text - 1u) text[n++] = (char)c;
    }
    return NULL;
}

void mon_mode_abort(void) {
    if (depth > 0 && !aborted) put_text(" *** BATCH JOB ABORTED ***\r\n");
    aborted = true;
}

void mon_mode_end(void) {
    if (depth == 0) return;
    ModeJob* j = &jobs[depth - 1];
    put_text("\r\n");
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
    depth--;
    if (depth == 0) aborted = false;
}
