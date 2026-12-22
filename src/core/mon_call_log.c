/*
 * mon_call_log.c - the monitor-call log of a session (mon_call_log.h).
 */
#include "mon_call_log.h"
#include "mon.h"
#include "mon_calling.h"
#include "mon_printf.h"
#include "mon_session.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The call being logged on this thread now (calls can be made inside a call: the inner one
 * points at the outer one and puts it back at its end). */
static _Thread_local MonCallLogRecord *current;

int mon_call_log_on(MonSession *s, const char *machine, MonCallLogWrite write, void *host)
{
    if (s == NULL || machine == NULL || write == NULL || strlen(machine) >= sizeof s->call_log_machine) {
        return -1;
    }
    memcpy(s->call_log_machine, machine, strlen(machine) + 1u);
    s->call_log_host = host;
    s->call_log_count = 0;
    s->call_log_write = write;
    return 0;
}

void mon_call_log_off(MonSession *s)
{
    if (s != NULL) {
        s->call_log_write = NULL;
        s->call_log_host = NULL;
    }
}

bool mon_call_log_is_on(const MonSession *s)
{
    return s != NULL && s->call_log_write != NULL;
}

/* ---- recording -------------------------------------------------------------------------- */

static void note(MonCallLogRecord *r, int write, int width, int phys, uint32_t addr, uint32_t value)
{
    if (r->count == r->room) {
        const size_t room = r->room ? r->room * 2u : 64u;
        MonCallLogEvent *e = realloc(r->events, room * sizeof *e);
        if (e == NULL) {
            r->lost++; /* said in the log after the call's reads and writes */
            return;
        }
        r->events = e;
        r->room = room;
    }
    MonCallLogEvent *e = &r->events[r->count++];
    e->addr = addr;
    e->value = value;
    e->write = (uint8_t)write;
    e->width = (uint8_t)width;
    e->phys = (uint8_t)phys;
}

static uint32_t w_read_word(void *cpu, uint32_t a)
{
    const uint32_t v = current->read_word(cpu, a);
    note(current, 0, 4, 0, a, v);
    return v;
}
static void w_write_word(void *cpu, uint32_t a, uint32_t v)
{
    note(current, 1, 4, 0, a, v);
    current->write_word(cpu, a, v);
}
static uint16_t w_read_halfword(void *cpu, uint32_t a)
{
    const uint16_t v = current->read_halfword(cpu, a);
    note(current, 0, 2, 0, a, v);
    return v;
}
static void w_write_halfword(void *cpu, uint32_t a, uint16_t v)
{
    note(current, 1, 2, 0, a, v);
    current->write_halfword(cpu, a, v);
}
static uint8_t w_read_byte(void *cpu, uint32_t a)
{
    const uint8_t v = current->read_byte(cpu, a);
    note(current, 0, 1, 0, a, v);
    return v;
}
static void w_write_byte(void *cpu, uint32_t a, uint8_t v)
{
    note(current, 1, 1, 0, a, v);
    current->write_byte(cpu, a, v);
}
static uint32_t w_read_phys_word(void *m, uint32_t a)
{
    const uint32_t v = current->read_phys_word(m, a);
    note(current, 0, 4, 1, a, v);
    return v;
}
static void w_write_phys_word(void *m, uint32_t a, uint32_t v)
{
    note(current, 1, 4, 1, a, v);
    current->write_phys_word(m, a, v);
}
static uint8_t w_read_phys_byte(void *m, uint32_t a)
{
    const uint8_t v = current->read_phys_byte(m, a);
    note(current, 0, 1, 1, a, v);
    return v;
}
static void w_write_phys_byte(void *m, uint32_t a, uint8_t v)
{
    note(current, 1, 1, 1, a, v);
    current->write_phys_byte(m, a, v);
}
static void w_set_k_flag(void *cpu, int value)
{
    current->k_set = 1;
    current->k = value;
    current->set_k_flag(cpu, value);
}
static void w_set_i1(void *cpu, uint32_t value)
{
    current->i1_set = 1;
    current->i1 = value;
    current->set_i1(cpu, value);
}
static uint16_t w_nd100_read_word(void *cpu, uint16_t a)
{
    const uint16_t v = current->nd100_read_word(cpu, a);
    note(current, 0, 2, 0, a, v);
    return v;
}
static uint16_t w_nd100_read_list_word(void *cpu, uint16_t a)
{
    const uint16_t v = current->nd100_read_list_word(cpu, a);
    note(current, 0, 2, 0, a, v);
    return v;
}
static void w_nd100_write_word(void *cpu, uint16_t a, uint16_t v)
{
    note(current, 1, 2, 0, a, v);
    current->nd100_write_word(cpu, a, v);
}
static void w_nd100_write_list_word(void *cpu, uint16_t a, uint16_t v)
{
    note(current, 1, 2, 0, a, v);
    current->nd100_write_list_word(cpu, a, v);
}

/* Each callback the call has is wrapped; one it does not have stays NULL. */
#define WRAP(field, wrapper) \
    do { rec->field = ctx->field; if (ctx->field) ctx->field = wrapper; } while (0)

void mon_call_log_begin(MonCallLogRecord *rec, MonContext *ctx, MonNd100 *nd100)
{
    memset(rec, 0, sizeof *rec);
    MonSession *s = mon_session();
    if (ctx == NULL || !mon_call_log_is_on(s)) {
        return;
    }
    rec->on = true;
    rec->session = s;
    rec->ctx = ctx;
    rec->nd100 = nd100;
    rec->outer = current;
    WRAP(read_word, w_read_word);
    WRAP(write_word, w_write_word);
    WRAP(read_halfword, w_read_halfword);
    WRAP(write_halfword, w_write_halfword);
    WRAP(read_byte, w_read_byte);
    WRAP(write_byte, w_write_byte);
    WRAP(read_phys_word, w_read_phys_word);
    WRAP(write_phys_word, w_write_phys_word);
    WRAP(read_phys_byte, w_read_phys_byte);
    WRAP(write_phys_byte, w_write_phys_byte);
    WRAP(set_k_flag, w_set_k_flag);
    WRAP(set_i1, w_set_i1);
    if (nd100 != NULL) {
        rec->nd100_read_word = nd100->read_word;
        rec->nd100_write_word = nd100->write_word;
        rec->nd100_read_list_word = nd100->read_list_word;
        rec->nd100_write_list_word = nd100->write_list_word;
        if (nd100->read_word) nd100->read_word = w_nd100_read_word;
        if (nd100->read_list_word) nd100->read_list_word = w_nd100_read_list_word;
        if (nd100->write_word) nd100->write_word = w_nd100_write_word;
        if (nd100->write_list_word)
            nd100->write_list_word = w_nd100_write_list_word;
        const uint16_t r[6] = { nd100->a, nd100->d, nd100->t, nd100->x, nd100->l, nd100->b };
        memcpy(rec->regs_in, r, sizeof r);
    }
    current = rec;
}

/* ---- writing ---------------------------------------------------------------------------- */

typedef struct Text {
    char  *p;
    size_t n, room;
} Text;

static void put(Text *t, const char *fmt, ...) MON_PRINTF_FUNC(2, 3);
static void put(Text *t, const char *fmt, ...)
{
    for (;;) {
        va_list ap;
        va_start(ap, fmt);
        const int k = vsnprintf(t->p ? t->p + t->n : NULL, t->p ? t->room - t->n : 0, fmt, ap);
        va_end(ap);
        if (k < 0) return;
        if (t->p && t->n + (size_t)k < t->room) {
            t->n += (size_t)k;
            return;
        }
        const size_t room = (t->room ? t->room * 2u : 1024u) + (size_t)k;
        char *p = realloc(t->p, room);
        if (p == NULL) return;
        t->p = p;
        t->room = room;
    }
}

static char text_char(uint8_t b)
{
    b &= 0x7Fu; /* SINTRAN text has parity in bit 7 */
    return (b >= 0x20u && b < 0x7Fu) ? (char)b : '.';
}

/* The bytes of one value, most significant first (ND-100 words left byte first; ND-500
 * memory is big-endian). */
static void put_value_text(Text *t, uint32_t v, int width)
{
    for (int k = width - 1; k >= 0; k--) {
        const char c = text_char((uint8_t)(v >> (8 * k)));
        put(t, "%c", c);
    }
}

static void put_number(Text *t, uint32_t v, int width, bool nd100)
{
    if (nd100 || width == 2) put(t, "%06oB", (unsigned)(v & 0xFFFFu));
    else if (width == 1) put(t, "%03oB", (unsigned)(v & 0xFFu));
    else put(t, "%011oB", (unsigned)v);
}

static void put_address(Text *t, uint32_t a, bool nd100)
{
    if (nd100) put(t, "%06oB", (unsigned)(a & 0xFFFFu));
    else put(t, "%011oB", (unsigned)a);
}

/* One run: neighbouring addresses, the same direction, width and space. */
static void put_run(Text *t, const MonCallLogEvent *e, size_t n, bool nd100)
{
    const char *unit = e->width == 1 ? "bytes" : e->width == 2 ? (nd100 ? "words" : "halfwords") : "words";
    put(t, "  %-6s ", e->write ? "write" : "read");
    if (e->phys) put(t, "physical ");
    put_address(t, e->addr, nd100);
    if (n > 1) {
        put(t, "..");
        put_address(t, e[n - 1].addr, nd100);
        put(t, ", %zu %s", n, unit);
    }
    put(t, ":");
    for (size_t i = 0; i < n; i++) {
        if (i > 0 && i % 8u == 0u) put(t, "\n        ");
        put(t, " ");
        put_number(t, e[i].value, e[i].width, nd100);
    }
    if (n > 1 || e->width > 1) {
        put(t, "  \"");
        for (size_t i = 0; i < n; i++) put_value_text(t, e[i].value, e[i].width);
        put(t, "\"");
    }
    put(t, "\n");
}

static void put_regs(Text *t, const char *what, const uint16_t r[6])
{
    put(t, "  %-6s A=%06oB D=%06oB T=%06oB X=%06oB L=%06oB B=%06oB\n", what, r[0], r[1], r[2], r[3],
        r[4], r[5]);
}

#define PUT_BACK(field) \
    do { ctx->field = rec->field; } while (0)

void mon_call_log_end(MonCallLogRecord *rec, MonResult result)
{
    if (!rec->on) {
        return;
    }
    MonContext *ctx = rec->ctx;
    MonNd100 *c = rec->nd100;
    PUT_BACK(read_word);
    PUT_BACK(write_word);
    PUT_BACK(read_halfword);
    PUT_BACK(write_halfword);
    PUT_BACK(read_byte);
    PUT_BACK(write_byte);
    PUT_BACK(read_phys_word);
    PUT_BACK(write_phys_word);
    PUT_BACK(read_phys_byte);
    PUT_BACK(write_phys_byte);
    PUT_BACK(set_k_flag);
    PUT_BACK(set_i1);
    if (c != NULL) {
        c->read_word = rec->nd100_read_word;
        c->read_list_word = rec->nd100_read_list_word;
        c->write_list_word = rec->nd100_write_list_word;
        c->write_word = rec->nd100_write_word;
    }
    current = rec->outer;

    MonSession *s = rec->session;
    if (!mon_call_log_is_on(s)) { /* switched off during the call */
        free(rec->events);
        return;
    }
    Text t = { NULL, 0, 0 };
    const bool nd100 = (c != NULL);
    const char *name = mon_get_long_name(ctx->mon_number);
    if (name == NULL || name[0] == '\0') name = mon_get_name(ctx->mon_number);
    /* a call built for the ND-100 only and not in the registry (205B, 331B, 342B): its calling table name */
    if ((name == NULL || name[0] == '\0') && nd100 && ctx->mon_number < MON_ND100_CALLS)
        name = mon_nd100_call_names[ctx->mon_number];
    put(&t, "#%u %s MON %oB %s  return to ", (unsigned)++s->call_log_count, s->call_log_machine,
        (unsigned)ctx->mon_number, name ? name : "(not in the registry)");
    put_address(&t, ctx->return_address, nd100);
    put(&t, "\n");
    if (nd100) {
        put_regs(&t, "in", rec->regs_in);
    } else {
        put(&t, "  %-6s %u argument%s", "in", (unsigned)ctx->arg_count, ctx->arg_count == 1u ? "" : "s");
        if (ctx->arg_count > 0u) put(&t, " at");
        for (uint32_t i = 0; i < ctx->arg_count && i < MON_MAX_ARGS; i++) {
            put(&t, " ");
            put_address(&t, ctx->arg_addresses[i], false);
        }
        put(&t, "\n");
    }
    for (size_t i = 0; i < rec->count;) {
        const MonCallLogEvent *e = &rec->events[i];
        const uint32_t step = nd100 ? 1u : e->width;
        size_t n = 1;
        while (i + n < rec->count) {
            const MonCallLogEvent *f = &rec->events[i + n];
            if (f->write != e->write || f->width != e->width || f->phys != e->phys
                || f->addr != e[n - 1].addr + step) {
                break;
            }
            n++;
        }
        put_run(&t, e, n, nd100);
        i += n;
    }
    if (rec->lost > 0u) {
        put(&t, "  (%zu reads and writes not logged: no memory for them)\n", rec->lost);
    }
    if (nd100) {
        const uint16_t r[6] = { c->a, c->d, c->t, c->x, c->l, c->b };
        put_regs(&t, "out", r);
    } else {
        put(&t, "  %-6s", "out");
        bool any = false;
        if (rec->i1_set) { put(&t, " W1="); put_number(&t, rec->i1, 4, false); any = true; }
        /* K as the call left it: the set_k_flag callback, else the context's error flag */
        put(&t, " K=%d", rec->k_set ? (rec->k ? 1 : 0) : (ctx->error_flag ? 1 : 0));
        (void)any;
        put(&t, "\n");
    }
    put(&t, "  return ");
    if (ctx->wait_requested) {
        put(&t, "waits, the call is made again after the wait\n");
    } else if (ctx->halt_requested) {
        put(&t, "%s: %s\n", ctx->program_ended ? "the program ends" : "stopped",
            ctx->halt_reason ? ctx->halt_reason : "(no text)");
    } else if (nd100) {
        if (c->skip == 1) put(&t, "skip (P+2), %s\n", result == MON_SUCCESS ? "ok" : "error");
        else if (c->skip == 0 && result != MON_SUCCESS) put(&t, "P+1, error %oB\n", (unsigned)c->a);
        else if (c->skip == 0) put(&t, "P+1, ok\n");
        else put(&t, "%s, no skip set\n", result == MON_SUCCESS ? "ok" : "error");
    } else if (result == MON_SUCCESS) {
        put(&t, "ok\n");
    } else {
        put(&t, "error %oB\n", (unsigned)ctx->error_code);
    }
    if (t.p != NULL) {
        s->call_log_write(s->call_log_host, t.p, t.n);
    }
    free(t.p);
    free(rec->events);
}
