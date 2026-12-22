/*
 * mon_batch.c - batch processes, initial commands, error device. See include/ndmon/mon_batch.h.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#include "mon_timeq.h"
#include "ndmon/mon_batch.h"

#include "ndmon/mon_clock.h"
#include "ndmon/mon_file_table.h"
#include "ndmon/mon_mode.h"
#include "ndmon/mon_parity.h"
#include "ndmon/mon_password.h"
#include "ndmon/mon_session.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

_Static_assert(MON_BATCH_MAX == sizeof mon_system()->batch_running / sizeof(bool), "batch table size");

/* The terminal number WHO-IS-ON shows for a batch process: process 1 is 670 on lane 2 (after the boot's
 * BATCH, and again after ABORT-BATCH 1 and BATCH), process 2 is 672 (a second BATCH). 3 to 5 are not
 * measured. */
static uint16_t batch_terminal(unsigned n) {
    return n == 1u ? 670u : n == 2u ? 672u : 0u;
}

unsigned mon_batch_start(char* why, size_t why_max) {
    MonSystem* sys = mon_system();
    unsigned n = 0u;
    for (unsigned i = 0; i < MON_BATCH_MAX && n == 0u; i++) {
        if (!sys->batch_running[i]) n = i + 1u;
    }
    if (n == 0u) {
        snprintf(why, why_max, "BATCH with every batch process running");
        return 0u;
    }
    const uint16_t term = batch_terminal(n);
    if (term == 0u) {
        snprintf(why, why_max, "BATCH starting batch process %u (only processes 1 and 2 are measured)", n);
        return 0u;
    }
    MonSession* s = &sys->batch[n - 1u];
    mon_session_init(s);
    /* WHO-IS-ON names SYSTEM for it (lane 2: BATCH given by SYSTEM, no job queued); LIST-BATCH-PROCESS
     * says "IDLE, NO USER LOGGED IN" for the same process. */
    snprintf(s->user, sizeof s->user, "SYSTEM");
    s->logged_in = true;
    s->terminal_no = term;
    /* Not a terminal: on the session list for WHO-IS-ON, with no terminal or background program. */
    s->listed = true;
    s->next = sys->sessions;
    sys->sessions = s;
    sys->batch_running[n - 1u] = true;
    /* INLOG and TIMON: set for a process the initial commands start (lane 2 TSB4: its row has OUT OF and the two
     * blanks, its job file missing or not); a typed BATCH leaves them as they are (TSB5 to TSB8: 0; TSB2: after
     * ABORT-BATCH 1 and BATCH, 670 went on counting). Which SINTRAN code stores them for the boot's process was
     * not read (S3CP stores INLOG at 102740B before an OPEN; TIMON's writer is in no segment carve). */
    if (sys->initial_running && !sys->batch_inlog[n - 1u])
    {
        sys->batch_inlog[n - 1u] = true;
        (void)clock_gettime(CLOCK_MONOTONIC, &sys->batch_timon[n - 1u]);
    }
    return n;
}

void mon_initial_commands_set_running(bool on)
{
    mon_system()->initial_running = on;
}

int mon_batch_out_of(unsigned n, uint32_t *minutes)
{
    MonSystem *sys = mon_system();
    if (n < 1u || n > MON_BATCH_MAX || minutes == NULL || !sys->batch_inlog[n - 1u])
        return 0;
    if (sys->clock_pinned)
    {
        *minutes = 0u;
        return 1;
    }
    struct timespec now;
    (void)clock_gettime(CLOCK_MONOTONIC, &now);
    const struct timespec *t = &sys->batch_timon[n - 1u];
    const int64_t secs = (int64_t)(now.tv_sec - t->tv_sec) - (now.tv_nsec < t->tv_nsec ? 1 : 0);
    *minutes =
        secs < 0 ? 0u
                 : (uint32_t)(secs / 60); /* RDIV truncates; one count a minute (lane 2 round 29) */
    return 1;
}

bool mon_batch_running(unsigned n) {
    return n >= 1u && n <= MON_BATCH_MAX && mon_system()->batch_running[n - 1u];
}

/* ABORT-BATCH 1 on lane 2 (nd-lang docs/measurements/batch-and-initial-commands-lane2-2026-12-09.md):
 * 670 SYSTEM was gone from WHO-IS-ON and LIST-BATCH-PROCESS showed 1 PASSIVE; a BATCH after it
 * started process 1 again as 670. */
static void process_reset(unsigned n);

int mon_batch_abort(unsigned n) {
    if (!mon_batch_running(n)) return -1;
    MonSystem* sys = mon_system();
    mon_session_remove(&sys->batch[n - 1u]);
    process_reset(n);
    sys->batch_running[n - 1u] = false;
    return 0;
}

void mon_initial_commands_clear(void) {
    mon_system()->initial_count = 0u;
}

int mon_initial_commands_add(const char* line, char* why, size_t why_max) {
    MonSystem* sys = mon_system();
    if (sys->initial_count >= MON_INITIAL_MAX) {
        snprintf(why, why_max, "more than %d initial commands", MON_INITIAL_MAX);
        return -1;
    }
    if (strlen(line) >= MON_INITIAL_LEN) {
        snprintf(why, why_max, "an initial command of %d characters or more", MON_INITIAL_LEN);
        return -1;
    }
    snprintf(sys->initial_commands[sys->initial_count++], MON_INITIAL_LEN, "%s", line);
    return 0;
}

size_t mon_initial_commands_count(void) {
    return mon_system()->initial_count;
}

const char* mon_initial_commands_at(size_t i) {
    return i < mon_system()->initial_count ? mon_system()->initial_commands[i] : NULL;
}

void mon_error_device_set(uint16_t device) {
    mon_system()->error_device = device;
    mon_system()->error_device_set = true;
}

bool mon_error_device_get(uint16_t* device) {
    if (!mon_system()->error_device_set) return false;
    *device = mon_system()->error_device;
    return true;
}

/* ---- The batch queue and the batch job (nd-lang docs/measurements/batch-jobs-2026-12-09.md, lane 2: SINTRAN III
 * VSX/500 L, jobs BJ1 to BJ7 and the pack's own (SYSTEM)LOAD-MODE:BATC). The S3CP routines APPEND-BATCH 103354B,
 * LIST-BATCH-QUEUE 104144B and the batch log-in are not carved yet (NDInsight .../re/command-processor/MODE-BATCH/
 * BATCH-103047.md, "Open"): what is here follows the measured bytes, and every case not measured stops by name. ---- */

typedef struct BatchEntry {
    char input[MON_BATCH_NAME_MAX];   /* as LIST-BATCH-QUEUE shows it: (SYSTEM)BJ2:BATC */
    char output[MON_BATCH_NAME_MAX];  /* as typed: BO2:SYMB */
} BatchEntry;

typedef struct BatchProcess {
    BatchEntry queue[MON_BATCH_QUEUE_MAX];
    size_t count;
    MonSession* bound;                /* the host's hidden session (mon_batch_bind) */
    bool active;                      /* a job runs */
    char user[32];                    /* its @ENTER user */
    uint8_t* text;                    /* the batch-input file's bytes, kept after two ESC for the next @ENTER */
    size_t len;
    size_t pos;                       /* where the next job of the file begins */
    char output[MON_BATCH_NAME_MAX];  /* the output file of the entry being run */
    int out_file;                     /* open while a job runs */
    int in_file;                      /* the batch-input file, open while its text is kept (143B gives its number:
                                       * 101B on lane 2, before the output's 102B; nd-lang probe MEXA; BUGS.md M169) */
} BatchProcess;

/* The batch processes' queues and jobs. All on the SINTRAN thread, as MonSystem is. */
static BatchProcess s_proc[MON_BATCH_MAX];
static MonBatchReady s_ready;
static void* s_ready_ctx;

static BatchProcess* proc(unsigned n) {
    return n >= 1u && n <= MON_BATCH_MAX ? &s_proc[n - 1u] : NULL;
}

/* ABORT-BATCH, or a new BATCH: the queue and a kept batch-input file go. (ABORT-BATCH of a process with a job
 * running is not measured: the command stops before this.) */
static void process_reset(unsigned n) {
    BatchProcess* p = proc(n);
    if (!p) return;
    if (p->bound) mon_session_remove(p->bound);
    free(p->text);
    memset(p, 0, sizeof *p);
}

void mon_batch_set_ready(MonBatchReady fn, void* ctx) {
    s_ready = fn;
    s_ready_ctx = ctx;
}

int mon_batch_append(unsigned n, const char* input, const char* output, char* why, size_t why_max) {
    BatchProcess* p = proc(n);
    if (!p || !mon_batch_running(n)) {
        snprintf(why, why_max, "APPEND-BATCH to batch process %u, which is not running", n);
        return -1;
    }
    if (p->count >= MON_BATCH_QUEUE_MAX) {
        snprintf(why, why_max, "APPEND-BATCH with %d jobs waiting (BATCH QUEUE FULL: the limit is not measured)",
                 MON_BATCH_QUEUE_MAX);
        return -1;
    }
    if (strlen(input) >= MON_BATCH_NAME_MAX || strlen(output) >= MON_BATCH_NAME_MAX) {
        snprintf(why, why_max, "APPEND-BATCH with a file name of %d characters or more", MON_BATCH_NAME_MAX);
        return -1;
    }
    snprintf(p->queue[p->count].input, MON_BATCH_NAME_MAX, "%s", input);
    snprintf(p->queue[p->count].output, MON_BATCH_NAME_MAX, "%s", output);
    p->count++;
    if (s_ready) s_ready(n, s_ready_ctx);
    return 0;
}

size_t mon_batch_queue_count(unsigned n) {
    const BatchProcess* p = proc(n);
    return p ? p->count : 0u;
}

const char* mon_batch_queue_input(unsigned n, size_t i) {
    const BatchProcess* p = proc(n);
    return p && i < p->count ? p->queue[i].input : NULL;
}

const char* mon_batch_queue_output(unsigned n, size_t i) {
    const BatchProcess* p = proc(n);
    return p && i < p->count ? p->queue[i].output : NULL;
}

bool mon_batch_active(unsigned n, const char** user) {
    const BatchProcess* p = proc(n);
    if (!p || !p->active) return false;
    if (user) *user = p->user;
    return true;
}

/* The bound session on WHO-IS-ON as the process (lane 2: "670  SYSTEM", and "===>    670  SYSTEM" from inside the
 * job, BO1). */
static void list_bound(unsigned n) {
    BatchProcess* p = proc(n);
    MonSystem* sys = mon_system();
    if (!p || !p->bound || p->bound->listed) return;
    p->bound->terminal_no = batch_terminal(n);
    p->bound->listed = true;
    p->bound->next = sys->sessions;
    sys->sessions = p->bound;
}

int mon_batch_bind(unsigned n, MonSession* s) {
    BatchProcess* p = proc(n);
    if (!p || !s || !mon_batch_running(n)) return -1;
    MonSystem* sys = mon_system();
    mon_session_remove(&sys->batch[n - 1u]);
    p->bound = s;
    snprintf(s->user, sizeof s->user, "SYSTEM");
    s->logged_in = true;
    list_bound(n);
    return 0;
}

void mon_batch_unbind(unsigned n) {
    BatchProcess* p = proc(n);
    MonSystem* sys = mon_system();
    if (!p || !p->bound) return;
    mon_session_remove(p->bound);
    p->bound = NULL;
    if (mon_batch_running(n) && !sys->batch[n - 1u].listed) {
        MonSession* s = &sys->batch[n - 1u];
        s->listed = true;
        s->next = sys->sessions;
        sys->sessions = s;
    }
}

/* Text to the output file, with even parity, as the job's own output (the bytes of BO1 to BO7 have it). */
static void out_text(int file, const char* s) {
    OpenFileEntry* e = mon_file_table_get(file);
    if (!e) return;
    for (; *s; s++) {
        const uint8_t b = mon_parity_even_byte((uint8_t)(*s & 0177));
        const size_t done = mon_file_host_write(e, &b, 1u);
        e->current_position += (uint32_t)done;
    }
    mon_file_note_write(e);
}

/* " 09.35.06     16 DECEMBER   1988", the form LOGOUT and the batch texts print. */
static void date_text(char* out, size_t max) {
    static const char* const months[12] = {"JANUARY", "FEBRUARY", "MARCH", "APRIL", "MAY", "JUNE", "JULY",
                                           "AUGUST", "SEPTEMBER", "OCTOBER", "NOVEMBER", "DECEMBER"};
    struct tm t;
    out[0] = '\0';
    if (!mon_date_host_to_sintran(mon_clock_now(), &t)) return;
    snprintf(out, max, " %02d.%02d.%02d     %2d %s   %d", t.tm_hour, t.tm_min, t.tm_sec, t.tm_mday,
             months[t.tm_mon % 12], t.tm_year + 1900);
}

/* A time of the batch end, as TIME-USED prints it: " nnnn SECS", " nnnn MINS nnnn SECS" (mon_command.c). */
static int time_text(char* out, size_t max, uint64_t seconds) {
    if (seconds / 60u > 99999u) return -1;
    if (seconds < 60u) snprintf(out, max, "%5u SECS", (unsigned)seconds);
    else snprintf(out, max, "%5u MINS %4u SECS", (unsigned)(seconds / 60u), (unsigned)(seconds % 60u));
    return 0;
}

static void drop_text(BatchProcess* p) {
    free(p->text);
    p->text = NULL;
    p->len = 0;
    if (p->in_file >= FILE_NUMBER_MIN) (void)mon_file_close(p->in_file);
    p->in_file = 0;
}

/* The next entry's batch-input file, read whole. 0; -1 with *why. */
static int take_entry(BatchProcess* p, char* why, size_t why_max) {
    BatchEntry e = p->queue[0];
    memmove(&p->queue[0], &p->queue[1], (p->count - 1u) * sizeof p->queue[0]);
    p->count--;
    snprintf(p->output, sizeof p->output, "%s", e.output);
    /* The batch process's own scratch file is open as 100B before the batch-input file (101B) and the output file
     * (102B): @LIST-OPEN-FILES in a job on lane 2 gave 100B (SCRATCH)SCRATCH35:DATA for batch process 1 and
     * SCRATCH36 for process 2, whichever ran first (nd-lang execution-info-kinds-lane2-2026-12-19.md section 7;
     * BUGS.md M169). Why the numbers start at 35 is not known (measured for processes 1 and 2 only). */
    const unsigned n = (unsigned)(p - s_proc) + 1u;
    MonSession* ses = mon_session();
    OpenFileEntry* scr = mon_file_table_get(FILE_NUMBER_MIN);
    if (!scr || !scr->in_use) {
        snprintf(ses->scratch_file, sizeof ses->scratch_file, "(SCRATCH)SCRATCH%02u", 34u + n);
        const int sf = mon_open_terminal_scratch_file();
        if (sf != FILE_NUMBER_MIN) {
            if (sf >= FILE_NUMBER_MIN) (void)mon_file_close(sf);
            snprintf(why, why_max, "the scratch file %s of batch process %u does not open as 100B (%d)",
                     ses->scratch_file, n, sf);
            return -1;
        }
    }
    const int f = mon_file_open(e.input, "SYMB", ACCESS_SEQ_READ);
    if (f < FILE_NUMBER_MIN) {
        snprintf(why, why_max, "the batch-input file %s does not open (%d): the batch process's error message on "
                 "the error device is not built", e.input, f);
        return -1;
    }
    OpenFileEntry* fe = mon_file_table_get(f);
    uint32_t size = 0;
    if (!fe || mon_file_size(fe, &size) != 0) {
        (void)mon_file_close(f);
        snprintf(why, why_max, "the batch-input file %s cannot be read", e.input);
        return -1;
    }
    p->text = malloc(size ? size : 1u);
    if (!p->text) {
        (void)mon_file_close(f);
        snprintf(why, why_max, "no memory for the batch-input file");
        return -1;
    }
    p->len = size ? mon_file_host_read(fe, p->text, size) : 0u;
    p->in_file = f;   /* stays open, as on SINTRAN III: the job's input file (143B T), closed by drop_text */
    return 0;
}

/* The @ENTER line at `pos`: the four fields user, password, project, time. Returns the position after its CR, or 0
 * when the first line is no @ENTER (case does not count: the job reader makes capitals, TCI 027071B). */
static size_t enter_line(const BatchProcess* p, size_t pos, char fields[4][32]) {
    char line[160];
    size_t n = 0;
    while (pos < p->len) {
        const int c = p->text[pos++] & 0177;
        if (c == '\r') break;
        if (c == '\n') continue;
        if (n + 1u < sizeof line) line[n++] = (char)toupper(c);
    }
    line[n] = '\0';
    if (strncmp(line, "@ENTER ", 7) != 0) return 0;
    memset(fields, 0, 4 * sizeof fields[0]);
    const char* s = line + 7;
    for (int i = 0; i < 4 && s; i++) {
        const char* comma = strchr(s, ',');
        const size_t len = comma ? (size_t)(comma - s) : strlen(s);
        snprintf(fields[i], sizeof fields[i], "%.*s", (int)(len < 31u ? len : 31u), s);
        s = comma ? comma + 1 : NULL;
    }
    return pos;
}

/* The batch heading, as lane 2 wrote it at the start of every job (BO1 to BO7, (SYSTEM)SYSTEM-OUTPUT-1:SYMB):
 * "\f\r\n SINTRAN III - VSX/500 L\r\n" the system's own line "\r\n\r\n --- SINTRAN III BATCH PROCESSOR ---\r\n\r\n
 * USER SYSTEM ENTERED AT" date "\r\n\r\n\r\nMAXIMUM TIME IS      1 MINUTES\r\n\f\r\n"; the @ENTER line itself is not
 * written. The version and system lines are the ones the log-in prints (mon_login.c). */
static void heading(ConsoleIO* out, const char* user, unsigned minutes) {
    char text[512], date[64];
    date_text(date, sizeof date);
    const char* name = mon_system()->system_name;
    snprintf(text, sizeof text,
             "\f\r\n SINTRAN III - VSX/500 L\r\n%s%s\r\n --- SINTRAN III BATCH PROCESSOR ---\r\n\r\n USER %s ENTERED AT%s"
             "\r\n\r\n\r\nMAXIMUM TIME IS%7u MINUTES\r\n\f\r\n",
             name, name[0] ? "\r\n" : "", user, date, minutes);
    for (const char* s = text; *s; s++) out->write_char(out->context, (unsigned char)*s);
}

/* The batch log-in from the @ENTER line at p->pos, then the job begun. */
static int job_start(unsigned n, char* why, size_t why_max) {
    BatchProcess* p = proc(n);
    char f[4][32];
    const size_t after = enter_line(p, p->pos, f);
    if (after == 0u) {
        /* lane 2, BJ2: nothing in the output file; on the error device the date, "*****BATCH ERROR; BATCH NUMBER
         * 1", "@ENTER COMMAND NOT FIRST COMMAND", "IN BATCH-INPUT FILE: (SYSTEM)BJ2:BATC" */
        drop_text(p);
        snprintf(why, why_max, "a batch job whose first line is no @ENTER: the BATCH ERROR text on the error device "
                               "is not built");
        return -1;
    }
    if (f[0][0] == '\0' || f[1][0] != '\0' || f[2][0] != '\0' || f[3][0] != '\0') {
        drop_text(p);
        snprintf(why, why_max, "@ENTER %s,%s,%s,%s: only a user with the password, project and time empty is "
                               "measured", f[0], f[1][0] ? "(password)" : "", f[2], f[3]);
        return -1;
    }
    MonPasswordValues v;
    char pwhy[160];
    if (mon_password_read(f[0], &v, pwhy, sizeof pwhy) != MON_PASSWORD_OK || mon_password_check("", &v) != MON_PASSWORD_OK) {
        /* lane 2, BJ6: "THERE IS NO USER NOSUCHUSER WITH THE SPECIFIED PASSWORD" and the batch-input file's name on
         * the error device, nothing in the output file */
        mon_password_wipe(&v, sizeof v);
        drop_text(p);
        snprintf(why, why_max, "@ENTER %s: no such user, or the user has a password: the BATCH ERROR text on the "
                               "error device is not built", f[0]);
        return -1;
    }
    mon_password_wipe(&v, sizeof v);
    const int out = mon_file_open(p->output, "SYMB", ACCESS_SEQ_APPEND);
    if (out < FILE_NUMBER_MIN) {
        drop_text(p);
        snprintf(why, why_max, "the batch output file %s does not open (%d): not measured", p->output, out);
        return -1;
    }
    if (mon_session_set_user(mon_session(), f[0]) != MON_PASSWORD_OK) {
        (void)mon_file_close(out);
        drop_text(p);
        snprintf(why, why_max, "@ENTER %s: the user cannot be made the batch session's", f[0]);
        return -1;
    }
    if (mon_mode_begin_batch(p->text, p->len, after, p->in_file, out) != 0) {
        (void)mon_file_close(out);
        drop_text(p);
        snprintf(why, why_max, "the batch job cannot begin (no memory, or a job runs)");
        return -1;
    }
    p->out_file = out;
    p->active = true;
    snprintf(p->user, sizeof p->user, "%s", mon_session()->user);
    list_bound(n);   /* after an aborted job the process was off WHO-IS-ON (mon_batch_job_end) */
    /* MAXIMUM TIME: the empty fourth field gave 1 (lane 2). The job is not stopped at it: not built. */
    heading(mon_mode_console(), p->user, 1u);
    return 1;
}

int mon_batch_job_begin(unsigned n, char* why, size_t why_max) {
    BatchProcess* p = proc(n);
    if (!p || !mon_batch_running(n) || p->active) return 0;
    for (;;) {
        if (!p->text) {
            if (p->count == 0u) return 0;
            if (take_entry(p, why, why_max) != 0) {
                drop_text(p);
                return -1;
            }
            p->pos = 0u;
        }
        /* After two ESC only line ends left: the file is done (lane 2, BJ1 ended after its second job). */
        size_t at = p->pos;
        while (at < p->len && ((p->text[at] & 0177) == '\r' || (p->text[at] & 0177) == '\n')) at++;
        if (at < p->len) {
            p->pos = at;
            break;
        }
        drop_text(p);
    }
    return job_start(n, why, why_max);
}

/* The batch end (066663B, BATCH-103047.md): after the job's last line "\r\n" (the end of the outermost level, as a
 * MODE job's) or the abort's restart CR LF, then " BATCH USER LOGGED OUT AT" date "\r\n\r\n ND-100 CPU TIME USED IS"
 * time "\r\n TIME LOGGED ON IS" time and a form feed with CR LF (lane 2, BO1, BO3, BO5). */
int mon_batch_job_end(unsigned n, char* why, size_t why_max) {
    BatchProcess* p = proc(n);
    if (!p || !p->active) return 0;
    mon_timeq_hold_end(
        mon_session()); /* a job ended in @HOLD (ABORT-BATCH) is out of the time queue */
    const bool aborted = !mon_mode_running();
    const bool esc = mon_mode_batch_esc_end();
    const size_t pos = mon_mode_batch_pos();
    int r = 0;
    mon_mode_end();
    char text[256], date[64], t[40];
    date_text(date, sizeof date);
    snprintf(text, sizeof text, " BATCH USER LOGGED OUT AT%s\r\n\r\n", date);
    out_text(p->out_file, text);
    uint64_t units = 0;
    if (mon_cpu_time_units(mon_session(), MON_CPU_ND100, false, &units) != 0 || time_text(t, sizeof t, units / 50u) != 0) {
        snprintf(why, why_max, "the batch end's ND-100 CPU TIME USED: no instructions-a-second from the host, or an "
                               "hour or more");
        r = -1;
    } else {
        snprintf(text, sizeof text, " ND-100 CPU TIME USED IS%s\r\n", t);
        out_text(p->out_file, text);
    }
    if (r == 0 && mon_session()->cpu_used[MON_CPU_ND500]) {
        /* TIME-USED prints the ND-500 line after a user ran ND-500 programs; in a batch end it is not measured */
        snprintf(why, why_max, "the batch end of a job that ran an ND-500 program (its CPU line is not measured)");
        r = -1;
    }
    if (r == 0) {
        if (time_text(t, sizeof t, mon_clock_logged_on_seconds()) != 0) {
            snprintf(why, why_max, "the batch end after an hour or more");
            r = -1;
        } else {
            snprintf(text, sizeof text, " TIME LOGGED ON IS%s\f\r\n", t);
            out_text(p->out_file, text);
        }
    }
    (void)mon_file_close(p->out_file);
    p->out_file = 0;
    mon_mode_batch_forget();
    p->active = false;
    /* The process shows SYSTEM on WHO-IS-ON between jobs (lane 2, after the boot's job). */
    snprintf(mon_session()->user, sizeof mon_session()->user, "SYSTEM");
    /* After the aborted BJ5 the process was not on WHO-IS-ON any more, after a job that ended at its end it was (lane
     * 2, measured once each); why is not carved. */
    if (aborted && p->bound) mon_session_remove(p->bound);
    p->pos = pos;
    bool later_job = false;   /* two ESC and more after them in the rest of the file */
    for (size_t i = pos; aborted && i + 2u < p->len && !later_job; i++)
        later_job = (p->text[i] & 0177) == 033 && (p->text[i + 1u] & 0177) == 033;
    if (later_job && r == 0) {
        /* Whether SINTRAN III goes on with a later @ENTER of the same file after an abort is not measured. */
        snprintf(why, why_max, "the rest of a batch-input file after an aborted job (not measured): not run");
        r = -1;
    }
    if (!esc || aborted) drop_text(p);   /* a file ended, or aborted: the next job is the next queue entry */
    return r;
}

unsigned mon_batch_of_session(const MonSession *s)
{
    MonSystem *sys = mon_system();
    if (s == NULL)
        return 0u;
    for (unsigned i = 0; i < MON_BATCH_MAX; i++)
    {
        if (!sys->batch_running[i])
            continue;
        const BatchProcess *p = proc(i + 1u);
        if (s == &sys->batch[i] || (p != NULL && p->bound == s))
            return i + 1u;
    }
    return 0u;
}
