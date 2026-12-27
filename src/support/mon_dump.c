/*
 * mon_dump.c - the dump of a program that was ended. See include/ndmon/mon_dump.h and
 * docs/dump-files.md (the form of the file).
 */
#include "mon_dump.h"
#include "mon.h"
#include "mon_config.h"
#include "mon_error_text.h"
#include "mon_errors.h"
#include "mon_file_rights.h"
#include "mon_file_table.h"
#include "mon_session.h"

#include <cJSON.h>
#include <ctype.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h> /* strcasecmp */
#include <sys/stat.h> /* stat: SHELL-DUMP of a dump that is not there */
#include <time.h>

/* NDMONLIB_COMMIT: the commit the library was built at, written on every build by
 * cmake/mon_commit_stamp.cmake (it is "unknown" outside a git checkout). */
#include "ndmonlib_commit.h"

/* ---- Growing bytes ------------------------------------------------------------------------ */

typedef struct Bytes {
    uint8_t *p;
    size_t   n, max;
    bool     failed; /* no memory */
} Bytes;

static bool bytes_room(Bytes *b, size_t more)
{
    if (b->failed) return false;
    if (b->n + more <= b->max) return true;
    size_t max = b->max ? b->max : 1024u;
    while (max < b->n + more) max *= 2u;
    uint8_t *p = (uint8_t *)realloc(b->p, max);
    if (!p) {
        b->failed = true;
        return false;
    }
    b->p = p;
    b->max = max;
    return true;
}

static void bytes_add(Bytes *b, const void *data, size_t n)
{
    if (n == 0 || !bytes_room(b, n)) return;
    memcpy(b->p + b->n, data, n);
    b->n += n;
}

static void bytes_text(Bytes *b, const char *s)
{
    bytes_add(b, s, strlen(s));
}

static void bytes_vprintf(Bytes *b, const char *fmt, va_list ap)
{
    char text[2048];
    (void)vsnprintf(text, sizeof text, fmt, ap); /* longer than that is cut */
    bytes_text(b, text);
}

static void bytes_printf(Bytes *b, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    bytes_vprintf(b, fmt, ap);
    va_end(ap);
}

static void bytes_u16(Bytes *b, uint16_t v)
{
    const uint8_t x[2] = { (uint8_t)(v >> 8), (uint8_t)v };
    bytes_add(b, x, 2);
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static uint32_t get32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void bytes_u32(Bytes *b, uint32_t v)
{
    uint8_t x[4];
    put32(x, v);
    bytes_add(b, x, 4);
}

/* CRC-32 (IEEE 802.3), as in zip and PNG. */
static uint32_t crc32_of(const uint8_t *p, size_t n)
{
    /* four bits at a time: entry i is i worked through the polynomial EDB88320 */
    static const uint32_t nibble[16] = {
        0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu, 0x76DC4190u, 0x6B6B51F4u, 0x4DB26158u, 0x5005713Cu,
        0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu, 0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu
    };
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; i++) {
        crc ^= p[i];
        crc = (crc >> 4) ^ nibble[crc & 15u];
        crc = (crc >> 4) ^ nibble[crc & 15u];
    }
    return ~crc;
}

/* ---- A dump being made ----------------------------------------------------------------------- */

#define MAX_BLOCKS  24u
#define TEXT_ROOM   (1024u * 1024u) /* kept for the report and the short blocks */
#define MAX_FIRST   128u            /* pages remembered against being given twice */
#define PHYSICAL_PAGES (1u << 22)

typedef struct Block {
    char     name[5];
    uint16_t version;
    uint16_t flags;
    cJSON   *json; /* a JSON block while it grows */
    Bytes    data;
} Block;

struct MonDump {
    char     kind[4];
    int64_t  made;
    Block    blocks[MAX_BLOCKS];
    size_t   block_count;
    Bytes    section[MON_DUMP_SECTIONS];
    unsigned on_line; /* registers on the last line of the report */
    unsigned frames;
    /* memory */
    uint32_t page_bytes;
    uint8_t *seen; /* a bit for each physical page that is here */
    uint32_t first_page[MAX_FIRST];
    char     first_space[MAX_FIRST];
    size_t   first_count;
    size_t   pages, left_out;
    /* the session's part of the report */
    Bytes    program, calls, files, output;
    /* the file */
    char     user[MON_USER_NAME_MAX];
    char     name[20]; /* NAME-001 */
    char     path[512];
    Bytes    file;
    size_t   written;
};

MonDump *mon_dump_new(const char *kind)
{
    MonDump *d = (MonDump *)calloc(1, sizeof *d);
    if (!d) return NULL;
    (void)snprintf(d->kind, sizeof d->kind, "%s", kind ? kind : "");
    d->made = (int64_t)time(NULL);
    return d;
}

void mon_dump_free(MonDump *d)
{
    if (!d) return;
    for (size_t i = 0; i < d->block_count; i++) {
        cJSON_Delete(d->blocks[i].json);
        free(d->blocks[i].data.p);
    }
    for (size_t i = 0; i < MON_DUMP_SECTIONS; i++) free(d->section[i].p);
    free(d->program.p);
    free(d->calls.p);
    free(d->files.p);
    free(d->output.p);
    free(d->seen);
    free(d->file.p);
    free(d);
}

void mon_dump_pin_time(MonDump *d, int64_t when)
{
    if (d) d->made = when;
}

/* The block of that name, made when it is not there; NULL when there is no room. */
static Block *block_of(MonDump *d, const char *name)
{
    for (size_t i = 0; i < d->block_count; i++) {
        if (strncmp(d->blocks[i].name, name, 4) == 0) return &d->blocks[i];
    }
    if (d->block_count >= MAX_BLOCKS) return NULL;
    Block *b = &d->blocks[d->block_count++];
    (void)snprintf(b->name, sizeof b->name, "%-4.4s", name);
    b->version = 1;
    return b;
}

/* As above with a JSON value in it, of the given kind (0 object, 1 array). */
static cJSON *json_of(MonDump *d, const char *name, int array)
{
    char padded[5];
    (void)snprintf(padded, sizeof padded, "%-4.4s", name);
    Block *b = block_of(d, padded);
    if (!b) return NULL;
    if (!b->json) b->json = array ? cJSON_CreateArray() : cJSON_CreateObject();
    return b->json;
}

void mon_dump_say(MonDump *d, MonDumpSection section, const char *fmt, ...)
{
    if (!d || (unsigned)section >= MON_DUMP_SECTIONS) return;
    va_list ap;
    va_start(ap, fmt);
    bytes_text(&d->section[section], "  ");
    bytes_vprintf(&d->section[section], fmt, ap);
    va_end(ap);
    /* a text that ends its line itself gets no second line end */
    Bytes *b = &d->section[section];
    while (b->n > 0 && (b->p[b->n - 1u] == '\n' || b->p[b->n - 1u] == '\r')) b->n--;
    bytes_text(b, "\n");
}

static void json_text(cJSON *o, const char *key, const char *fmt, ...)
{
    char text[2048];
    va_list ap;
    if (!o) return;
    va_start(ap, fmt);
    (void)vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    /* JSON is UTF-8; a byte above 176B, and a control character, is not text here */
    for (char *p = text; *p; p++) {
        const unsigned char c = (unsigned char)*p;
        if (c >= 0x7Fu || (c < 0x20u && c != '\n' && c != '\r' && c != '\t')) *p = '?';
    }
    (void)cJSON_AddStringToObject(o, key, text);
}

void mon_dump_set(MonDump *d, const char *block, const char *key, const char *fmt, ...)
{
    char text[2048];
    va_list ap;
    if (!d) return;
    va_start(ap, fmt);
    (void)vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    json_text(json_of(d, block, 0), key, "%s", text);
}

void mon_dump_register(MonDump *d, const char *name, uint32_t value, bool shown)
{
    if (!d) return;
    json_text(json_of(d, "REGS", 0), name, "%oB", (unsigned)value);
    if (!shown) return;
    Bytes *s = &d->section[MON_DUMP_REGISTERS];
    if (d->on_line == 4u) {
        bytes_text(s, "\n");
        d->on_line = 0;
    }
    char one[64];
    (void)snprintf(one, sizeof one, "%s=%oB", name, (unsigned)value);
    bytes_printf(s, "  %-18s", one);
    d->on_line++;
}

void mon_dump_frame(MonDump *d, uint32_t address, uint32_t base, const char *text)
{
    if (!d) return;
    cJSON *a = json_of(d, "CALL", 1);
    if (a) {
        cJSON *o = cJSON_CreateObject();
        json_text(o, "address", "%oB", (unsigned)address);
        json_text(o, "base", "%oB", (unsigned)base);
        if (text) json_text(o, "text", "%s", text);
        if (o && !cJSON_AddItemToArray(a, o)) cJSON_Delete(o);
    }
    d->frames++;
    char at[24], b[24];
    (void)snprintf(at, sizeof at, "P=%oB", (unsigned)address);
    (void)snprintf(b, sizeof b, "B=%oB", (unsigned)base);
    mon_dump_say(d, MON_DUMP_CALLS, "%2u  %-16s%-16s%s", d->frames, at, b, text ? text : "");
}

void mon_dump_last_address(MonDump *d, uint32_t address)
{
    if (!d) return;
    cJSON *a = json_of(d, "LAST", 1);
    char text[24];
    (void)snprintf(text, sizeof text, "%oB", (unsigned)address);
    cJSON *s = a ? cJSON_CreateString(text) : NULL;
    if (s && !cJSON_AddItemToArray(a, s)) cJSON_Delete(s);
}

int mon_dump_binary(MonDump *d, const char *block, uint16_t version, const void *data, size_t n)
{
    char padded[5];
    if (!d) return -1;
    (void)snprintf(padded, sizeof padded, "%-4.4s", block);
    Block *b = block_of(d, padded);
    if (!b) return -1;
    b->version = version;
    b->data.n = 0;
    bytes_add(&b->data, data, n);
    return b->data.failed ? -1 : 0;
}

void mon_dump_not_made(MonDump *d, const char *block, const char *reason)
{
    char padded[5];
    if (!d) return;
    (void)snprintf(padded, sizeof padded, "%-4.4s", block);
    Block *b = block_of(d, padded);
    if (!b) return;
    cJSON_Delete(b->json);
    b->json = NULL;
    b->data.n = 0;
    bytes_text(&b->data, reason);
    b->flags |= MON_DUMP_FLAG_NOT_MADE;
    mon_dump_say(d, MON_DUMP_NOTES, "%s could not be made: %s", block, reason);
}

/* ---- Memory ----------------------------------------------------------------------------------- */

void mon_dump_memory(MonDump *d, uint32_t page_bytes)
{
    if (!d) return;
    Block *b = block_of(d, "MEM ");
    if (!b || b->data.n) return;
    d->page_bytes = page_bytes;
    bytes_u32(&b->data, page_bytes);
    d->seen = (uint8_t *)calloc(PHYSICAL_PAGES / 8u, 1);
}

int mon_dump_page(MonDump *d, char space, uint32_t virtual_page, uint32_t physical_page,
                  const uint8_t *data)
{
    if (!d || !d->page_bytes) return -1;
    Block *b = block_of(d, "MEM ");
    if (!b) return -1;
    for (size_t i = 0; i < d->first_count; i++) {
        if (d->first_page[i] == virtual_page && d->first_space[i] == space) return 0;
    }
    if (d->first_count < MAX_FIRST) {
        d->first_page[d->first_count] = virtual_page;
        d->first_space[d->first_count++] = space;
    }
    uint8_t flags = 0;
    const bool known = d->seen && physical_page < PHYSICAL_PAGES;
    if (known && (d->seen[physical_page / 8u] & (1u << (physical_page % 8u)))) {
        flags = 2u;
    } else {
        uint32_t i = 0;
        while (i < d->page_bytes && data[i] == 0) i++;
        if (i == d->page_bytes) flags = 1u;
    }
    /* all the other blocks so far, and room for the report and those still to come */
    size_t used = TEXT_ROOM;
    for (size_t i = 0; i < d->block_count; i++) used += d->blocks[i].data.n + 16u;
    const size_t more = 12u + (flags ? 0u : d->page_bytes);
    if (used + more > MON_DUMP_MAX_BYTES) {
        b->flags |= MON_DUMP_FLAG_CUT;
        d->left_out++;
        return -1;
    }
    const uint8_t head[4] = { (uint8_t)space, flags, 0, 0 };
    bytes_add(&b->data, head, 4);
    bytes_u32(&b->data, virtual_page);
    bytes_u32(&b->data, physical_page);
    if (!flags) {
        bytes_add(&b->data, data, d->page_bytes);
        if (known) d->seen[physical_page / 8u] |= (uint8_t)(1u << (physical_page % 8u));
    }
    d->pages++;
    return b->data.failed ? -1 : 0;
}

int mon_dump_memory_page(const MonDumpBlock *mem, char space, uint32_t virtual_page,
                         const uint8_t **data, uint32_t *page_bytes, bool *zero)
{
    *data = NULL;
    *zero = false;
    if (mem->length < 4u) return -1;
    const uint32_t size = get32(mem->data);
    *page_bytes = size;
    if (size == 0 || size > 65536u) return -1;
    /* the page, then (when it is a mark) the one of the same physical page that has the data */
    uint32_t physical = 0;
    bool looking_physical = false;
    for (int round = 0; round < 2; round++) {
        size_t at = 4;
        while (at < mem->length) {
            if (mem->length - at < 12u) return -1;
            const uint8_t *r = mem->data + at;
            const uint8_t flags = r[1];
            const size_t body = (flags & 3u) ? 0u : size;
            if (mem->length - at - 12u < body) return -1;
            if (looking_physical) {
                if (body && get32(r + 8) == physical) {
                    *data = r + 12;
                    return 1;
                }
            } else if ((char)r[0] == space && get32(r + 4) == virtual_page) {
                if (body) {
                    *data = r + 12;
                    return 1;
                }
                if (flags & 1u) {
                    *zero = true;
                    return 1;
                }
                physical = get32(r + 8);
                looking_physical = true;
                break;
            }
            at += 12u + body;
        }
        if (!looking_physical) return 0;
    }
    return -1; /* the mark names a page that is not here */
}

/* ---- The rings ----------------------------------------------------------------------------------- */

uint32_t mon_call_ring_begin(const MonContext *ctx, const uint16_t *regs)
{
    MonSession *s = mon_session();
    const uint32_t index = s->call_count++;
    MonCallRecord *r = &s->calls[index % MON_CALL_RING];
    memset(r, 0, sizeof *r);
    r->number = ctx->mon_number;
    r->program_no = s->program_no;
    r->nd100 = regs != NULL;
    if (regs) {
        r->at = ctx->return_address;
        r->count = 6;
        for (int i = 0; i < 6; i++) r->in[i] = regs[i];
    } else {
        r->at = ctx->instruction_address;
        r->count = (uint8_t)(ctx->arg_count > MON_CALL_ARGS ? MON_CALL_ARGS : ctx->arg_count);
        for (int i = 0; i < r->count; i++) r->in[i] = ctx->arg_addresses[i];
    }
    s->call_now = index;
    return index;
}

void mon_call_ring_end(uint32_t index, const MonContext *ctx, int result, const uint16_t *regs)
{
    MonSession *s = mon_session();
    if (s->call_count - index > MON_CALL_RING) return; /* the calls inside it filled the ring */
    MonCallRecord *r = &s->calls[index % MON_CALL_RING];
    r->done = true;
    r->waited = ctx->wait_requested != 0;
    r->halted = ctx->halt_requested != 0;
    r->result = result;
    r->error = ctx->error_code;
    if (regs) {
        for (int i = 0; i < 6; i++) r->out[i] = regs[i];
    }
}

uint32_t mon_call_ring_value(uint32_t argument, uint32_t value)
{
    MonSession *s = mon_session();
    if (argument < MON_CALL_ARGS && s->call_count && s->call_count - s->call_now <= MON_CALL_RING) {
        MonCallRecord *r = &s->calls[s->call_now % MON_CALL_RING];
        r->value[argument] = value;
        r->value_set |= 1u << argument;
    }
    return value;
}

void mon_console_ring_put(uint8_t byte)
{
    MonSession *s = mon_session();
    s->console_out[s->console_out_count++ % MON_CONSOLE_RING] = byte;
}

/* ---- The session's part -------------------------------------------------------------------------- */

static void time_text(int64_t when, char *out, size_t size)
{
    const time_t t = (time_t)when;
    struct tm tm;
#ifdef _WIN32
    if (localtime_s(&tm, &t) != 0) memset(&tm, 0, sizeof tm);
#else
    if (!localtime_r(&t, &tm)) memset(&tm, 0, sizeof tm);
#endif
    if (strftime(out, size, "%Y-%m-%d %H:%M:%S", &tm) == 0) out[0] = '\0';
}

/* The program's file without folders. */
static const char *base_name(const char *path)
{
    const char *base = path;
    for (const char *p = path; *p; p++) {
        if (*p == '/' || *p == '\\') base = p + 1;
    }
    return base;
}

/* The first 10 characters of the program's name, those a SINTRAN file name has. */
static void dump_base(const char *program, char out[11])
{
    size_t n = 0;
    const char *p = base_name(program);
    if (*p == '(') { /* (USER)NAME */
        const char *e = strchr(p, ')');
        if (e) p = e + 1;
    }
    for (; *p && *p != '.' && *p != ':' && *p != '\'' && n < 10u; p++) {
        const int c = toupper((unsigned char)*p);
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-') out[n++] = (char)c;
    }
    if (n == 0) {
        memcpy(out, "PROGRAM", 8);
        return;
    }
    out[n] = '\0';
}

static void say_program(MonDump *d, const MonSession *s)
{
    const MonProgram *p = &s->program;
    char when[40], started[40];
    time_text(d->made, when, sizeof when);
    time_text(p->started, started, sizeof started);
    cJSON *o = json_of(d, "PROG", 0);
    json_text(o, "kind", "%s", d->kind);
    json_text(o, "name", "%s", p->name);
    json_text(o, "user", "%s", s->user);
    json_text(o, "terminal", "%u", (unsigned)s->terminal_no);
    json_text(o, "command_line", "%s", p->command_line);
    json_text(o, "started", "%s", p->started ? started : "");
    json_text(o, "ended", "%s", when);
    bytes_printf(&d->program, "Program        %s\n", base_name(p->name));
    bytes_printf(&d->program, "Parameters     %s\n", p->command_line);
    bytes_printf(&d->program, "User           %s, terminal %u\n", s->user, (unsigned)s->terminal_no);
    if (p->started) bytes_printf(&d->program, "Started        %s (host time)\n", started);
    bytes_printf(&d->program, "Ended          %s (host time)\n", when);
}

static void call_line(Bytes *out, const MonCallRecord *r)
{
    const char *name = mon_get_name(r->number);
    char number[16];
    (void)snprintf(number, sizeof number, "%oB", (unsigned)r->number);
    bytes_printf(out, "  MON %-6s%-10s at %oB", number, name ? name : "", (unsigned)r->at);
    if (r->nd100) {
        bytes_printf(out, "  T=%oB A=%oB D=%oB X=%oB", (unsigned)r->in[0], (unsigned)r->in[1],
                     (unsigned)r->in[2], (unsigned)r->in[3]);
        if (r->done) bytes_printf(out, " -> A=%oB D=%oB", (unsigned)r->out[1], (unsigned)r->out[2]);
    } else {
        for (int i = 0; i < r->count; i++) {
            bytes_printf(out, "%s%oB", i ? ", " : "  ", (unsigned)r->in[i]);
            if (r->value_set & (1u << i)) bytes_printf(out, "=%oB", (unsigned)r->value[i]);
        }
    }
    if (!r->done) bytes_text(out, " (not ended)");
    else if (r->waited) bytes_text(out, " (waits)");
    else if (r->halted) bytes_text(out, " (stopped the program)");
    else if (r->result != MON_SUCCESS) bytes_printf(out, " error %oB", (unsigned)r->error);
    bytes_text(out, "\n");
}

static void say_calls(MonDump *d, const MonSession *s)
{
    cJSON *a = json_of(d, "MONC", 1);
    const uint32_t have = s->call_count < MON_CALL_RING ? s->call_count : MON_CALL_RING;
    for (uint32_t i = s->call_count - have; i != s->call_count; i++) {
        const MonCallRecord *r = &s->calls[i % MON_CALL_RING];
        cJSON *o = cJSON_CreateObject();
        const char *name = mon_get_name(r->number);
        json_text(o, "number", "%oB", (unsigned)r->number);
        json_text(o, "name", "%s", name ? name : "");
        json_text(o, "at", "%oB", (unsigned)r->at);
        (void)cJSON_AddNumberToObject(o, "program", (double)r->program_no);
        cJSON *args = cJSON_AddObjectToObject(o, r->nd100 ? "in" : "arguments");
        static const char *const reg[6] = { "T", "A", "D", "X", "L", "B" };
        for (int k = 0; k < r->count; k++) {
            char key[12];
            (void)snprintf(key, sizeof key, "%d", k);
            if (r->nd100) json_text(args, reg[k], "%oB", (unsigned)r->in[k]);
            else if (r->value_set & (1u << k))
                json_text(args, key, "%oB=%oB", (unsigned)r->in[k], (unsigned)r->value[k]);
            else json_text(args, key, "%oB", (unsigned)r->in[k]);
        }
        if (r->nd100 && r->done) {
            cJSON *after = cJSON_AddObjectToObject(o, "out");
            for (int k = 0; k < 6; k++) json_text(after, reg[k], "%oB", (unsigned)r->out[k]);
        }
        json_text(o, "state", "%s", !r->done ? "not ended" : r->waited ? "waits" : r->halted ? "stopped the program" : "done");
        if (r->done) {
            json_text(o, "result", "%d", r->result);
            json_text(o, "error", "%oB", (unsigned)r->error);
        }
        if (o && (!a || !cJSON_AddItemToArray(a, o))) cJSON_Delete(o);
        if (s->call_count - i <= 16u) call_line(&d->calls, r);
    }
}

static void say_files(MonDump *d, const MonSession *s)
{
    cJSON *a = json_of(d, "FILE", 1);
    for (int i = 0; i < FILE_TABLE_SIZE; i++) {
        const OpenFileEntry *e = &s->open_files[i];
        if (!e->in_use) continue;
        const char *name = e->is_terminal ? "TERMINAL" : base_name(e->host_path);
        cJSON *o = cJSON_CreateObject();
        json_text(o, "number", "%oB", (unsigned)(FILE_NUMBER_MIN + i));
        json_text(o, "name", "%s", name);
        json_text(o, "access", "%u", (unsigned)e->access_mode);
        json_text(o, "position", "%oB", (unsigned)e->current_position);
        json_text(o, "bytes", "%oB", (unsigned)e->object_entry.bytes_in_file);
        if (e->mapped_as_segment) json_text(o, "segment", "%oB", (unsigned)e->mapped_segment_no);
        if (o && (!a || !cJSON_AddItemToArray(a, o))) cJSON_Delete(o);
        bytes_printf(&d->files, "  %oB %-24s access %u, position %oB, %oB bytes", (unsigned)(FILE_NUMBER_MIN + i),
                     name, (unsigned)e->access_mode, (unsigned)e->current_position,
                     (unsigned)e->object_entry.bytes_in_file);
        if (e->mapped_as_segment) bytes_printf(&d->files, ", segment %oB", (unsigned)e->mapped_segment_no);
        bytes_text(&d->files, "\n");
    }
}

static void say_session(MonDump *d, const MonSession *s)
{
    cJSON *o = json_of(d, "SESS", 0);
    json_text(o, "user", "%s", s->user);
    json_text(o, "terminal", "%u", (unsigned)s->terminal_no);
    json_text(o, "command_buffer", "%s", s->command_buffer);
    json_text(o, "input_bytes_waiting", "%u", (unsigned)s->tin_count);
    cJSON *a = o ? cJSON_AddArrayToObject(o, "reservations") : NULL;
    const MonSystem *sys = mon_system();
    for (unsigned i = 0; a && i < MAX_DEVICES; i++) {
        const ReservationEntry *r = &sys->reservations[i];
        if (!r->reserved_input && !r->reserved_output) continue;
        char text[40];
        (void)snprintf(text, sizeof text, "%oB%s%s", i, r->reserved_input ? " in" : "", r->reserved_output ? " out" : "");
        cJSON *t = cJSON_CreateString(text);
        if (t && !cJSON_AddItemToArray(a, t)) cJSON_Delete(t);
    }
}

static void say_output(MonDump *d, const MonSession *s)
{
    uint8_t text[MON_CONSOLE_RING] = { 0 };
    const uint32_t have = s->console_out_count < MON_CONSOLE_RING ? s->console_out_count : MON_CONSOLE_RING;
    for (uint32_t i = 0; i < have; i++)
        text[i] = s->console_out[(s->console_out_count - have + i) % MON_CONSOLE_RING];
    (void)mon_dump_binary(d, "CONS", 1, text, have);
    /* the last 24 lines */
    uint32_t from = have;
    unsigned lines = 0;
    while (from > 0) {
        if (text[from - 1u] == '\n' && from != have && ++lines == 24u) break;
        from--;
    }
    bool at_start = true;
    for (uint32_t i = from; i < have; i++) {
        const uint8_t c = text[i] & 0x7Fu;
        if (c == '\r') continue;
        if (at_start) bytes_text(&d->output, "  ");
        at_start = c == '\n';
        if (c == '\n') bytes_text(&d->output, "\n");
        else if (c >= 0x20u && c < 0x7Fu) bytes_add(&d->output, &c, 1);
        else bytes_printf(&d->output, "<%o>", (unsigned)c);
    }
    if (!at_start) bytes_text(&d->output, "\n");
}

/* ---- The file ---------------------------------------------------------------------------------------- */

/* NAME of a dump of ours: 1 to 10 of A-Z 0-9 -, a -, three digits. */
static bool our_name(const char *name, size_t n)
{
    if (n < 5u || n > 14u || name[n - 4u] != '-') return false;
    for (size_t i = n - 3u; i < n; i++) {
        if (!isdigit((unsigned char)name[i])) return false;
    }
    for (size_t i = 0; i < n - 4u; i++) {
        const unsigned char c = (unsigned char)name[i];
        if (!((c >= 'A' && c <= 'Z') || isdigit(c) || c == '-')) return false;
    }
    return true;
}

static const uint8_t end_block[16] = { 'E', 'N', 'D', ' ', 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };

typedef struct Old {
    char    name[20];
    char    path[512];
    int64_t time;
    bool    complete;
} Old;

static int old_order(const void *a, const void *b)
{
    const Old *x = (const Old *)a, *y = (const Old *)b;
    if (x->time != y->time) return x->time < y->time ? -1 : 1;
    return strcmp(x->name, y->name);
}

#define LIST_MAX 4096u

/* The dumps of user that this writer made, in the user's dump folder beside the SINTRAN root
 * (mon_dump_host_folder): the name form, the first line, and for a complete one the END block.
 * The newest last. Returns the count, -1 with why. *out is the caller's to free. */
static int our_dumps(const char *user, Old **out, char *why, size_t why_max)
{
    char folder[480]; /* room for /NAME-001.DUMP in Old.path */
    *out = NULL;
    if (mon_dump_host_folder(user, false, folder, sizeof folder, why, why_max) != 0) return -1;
    char (*names)[20] = calloc(LIST_MAX, sizeof *names);
    if (!names) {
        (void)snprintf(why, why_max, "no memory");
        return -1;
    }
    size_t count = 0;
    if (mon_dump_host_list(folder, names, LIST_MAX, &count) != 0) {
        (void)snprintf(why, why_max, "the dump folder of user %s could not be listed", user);
        free(names);
        return -1;
    }
    Old *old = (Old *)calloc(count ? count : 1u, sizeof *old);
    int n = 0;
    for (size_t i = 0; old && i < count; i++) {
        const size_t len = strlen(names[i]);
        if (!our_name(names[i], len)) continue;
        Old *o = &old[n];
        memcpy(o->name, names[i], len + 1u);
        uint8_t first[10], last[16];
        (void)snprintf(o->path, sizeof o->path, "%s/%s." MON_DUMP_TYPE, folder, o->name);
        if (mon_dump_host_ends(o->path, first, sizeof first, last, sizeof last, &o->time) != 0) continue;
        if (memcmp(first, "NDDUMP 1 ", 9) != 0) continue;
        o->complete = memcmp(last, end_block, sizeof end_block) == 0;
        n++;
    }
    free(names);
    if (!old) {
        (void)snprintf(why, why_max, "no memory");
        return -1;
    }
    qsort(old, (size_t)n, sizeof *old, old_order);
    *out = old;
    return n;
}

int mon_dump_begin(MonDump *d, MonSession *session, MonDumpResult *res)
{
    memset(res, 0, sizeof *res);
    if (!d) {
        (void)snprintf(res->why, sizeof res->why, "no memory");
        return -1;
    }
    MonSession *before = mon_session_serve(session);
    MonSession *s = mon_session();
    say_program(d, s);
    say_session(d, s);
    say_files(d, s);
    say_calls(d, s);
    say_output(d, s);
    cJSON *vers = json_of(d, "VERS", 0);
    if (!cJSON_HasObjectItem(vers, "ndmonlib")) json_text(vers, "ndmonlib", "%s", NDMONLIB_COMMIT);
    int r = -1;
    size_t k = 0;
    for (; s->user[k] && k < sizeof d->user - 1u; k++) d->user[k] = (char)toupper((unsigned char)s->user[k]);
    d->user[k] = '\0';
    Old *old = NULL;
    if (!d->user[0] || !mon_config_get_user_index(d->user, NULL, NULL)) {
        (void)snprintf(res->why, sizeof res->why, "user %s is not in the user list of the SINTRAN root", d->user);
    } else {
        char folder[512];
        const int n = mon_dump_host_folder(d->user, true, folder, sizeof folder, res->why, sizeof res->why) != 0
                          ? -1
                          : our_dumps(d->user, &old, res->why, sizeof res->why);
        if (n >= 0) {
            char base[11];
            dump_base(s->program.name, base);
            unsigned number = 1;
            const size_t len = strlen(base);
            for (int i = 0; i < n; i++) {
                if (strncmp(old[i].name, base, len) != 0 || old[i].name[len] != '-' || strlen(old[i].name) != len + 4u)
                    continue;
                const unsigned long v = strtoul(old[i].name + len + 1u, NULL, 10);
                if (v >= number) number = (unsigned)v + 1u;
            }
            /* past 999, and when the name is another file's: the lowest free number */
            bool made = false;
            for (unsigned tries = 0; tries < 999u && !made; tries++, number++) {
                if (number > 999u) number = 1;
                (void)snprintf(d->name, sizeof d->name, "%s-%03u", base, number);
                const int c = mon_dump_host_create(folder, d->name, d->path, sizeof d->path, res->why,
                                                   sizeof res->why);
                if (c == 0) made = true;
                else if (c != MON_FILE_CREATE_EXISTS) break;
            }
            if (made) r = 0;
            else if (!res->why[0]) (void)snprintf(res->why, sizeof res->why, "no free dump name for %s", base);
        }
        free(old);
    }
    (void)mon_session_serve(before);
    return r;
}

static void section_text(Bytes *t, const char *title, const Bytes *body)
{
    if (body->n == 0) return;
    bytes_printf(t, "\n%s\n", title);
    bytes_add(t, body->p, body->n);
    if (body->p[body->n - 1u] != '\n') bytes_text(t, "\n");
}

int mon_dump_assemble(MonDump *d, MonDumpResult *res)
{
    static const char *const titles[MON_DUMP_SECTIONS] = {
        "Why it ended", "Where", "The instruction", "Registers (octal)", "Call chain, the newest first", "Not taken"
    };
    Bytes text = { 0 };
    char when[40];
    bool failed = false;
    if (!d) return -1;
    time_text(d->made, when, sizeof when);
    bytes_add(&text, d->program.p, d->program.n);
    for (int i = 0; i < MON_DUMP_NOTES; i++) section_text(&text, titles[i], &d->section[i]);
    section_text(&text, "The last monitor calls, the newest last (argument address=value)", &d->calls);
    section_text(&text, "Open files", &d->files);
    section_text(&text, "The last lines on the terminal", &d->output);
    /* the JSON blocks take their final form before they are counted */
    for (size_t i = 0; i < d->block_count; i++) {
        Block *b = &d->blocks[i];
        if (!b->json) continue;
        char *j = cJSON_PrintUnformatted(b->json);
        if (j) bytes_text(&b->data, j);
        else failed = true;
        cJSON_free(j);
        cJSON_Delete(b->json);
        b->json = NULL;
    }
    if (d->left_out)
        mon_dump_say(d, MON_DUMP_NOTES, "%zu pages of memory: the dump is at its limit of 32 MB", d->left_out);
    section_text(&text, titles[MON_DUMP_NOTES], &d->section[MON_DUMP_NOTES]);
    bytes_text(&text, "\nIn the blocks after this text (read them with nddump)\n");
    for (size_t i = 0; i < d->block_count; i++) {
        const Block *b = &d->blocks[i];
        bytes_printf(&text, "  %s %zu bytes%s%s\n", b->name, b->data.n,
                     (b->flags & MON_DUMP_FLAG_NOT_MADE) ? " (could not be made)" : "",
                     (b->flags & MON_DUMP_FLAG_CUT) ? " (cut)" : "");
        failed = failed || b->data.failed;
    }
    if (d->pages) bytes_printf(&text, "  MEM holds %zu pages of %u bytes\n", d->pages, (unsigned)d->page_bytes);

    /* CR LF line ends, and the length of it all in the first line */
    Bytes crlf = { 0 };
    for (size_t i = 0; i < text.n; i++) {
        if (text.p[i] == '\n') bytes_text(&crlf, "\r\n");
        else if (text.p[i] >= 0x20u && text.p[i] < 0x7Fu) bytes_add(&crlf, &text.p[i], 1);
        else bytes_text(&crlf, "?");
    }
    const size_t first = 9u + strlen(d->kind) + 1u + 10u + 2u;
    bytes_printf(&d->file, "NDDUMP 1 %s %010zu\r\n", d->kind, first + crlf.n);
    bytes_add(&d->file, crlf.p, crlf.n);
    const uint8_t mark[2] = { 0xFFu, 0u };
    bytes_add(&d->file, mark, 2);
    for (size_t i = 0; i < d->block_count; i++) {
        Block *b = &d->blocks[i];
        bytes_add(&d->file, b->name, 4);
        bytes_u16(&d->file, b->version);
        bytes_u16(&d->file, b->flags);
        bytes_u32(&d->file, (uint32_t)b->data.n);
        bytes_u32(&d->file, crc32_of(b->data.p, b->data.n));
        bytes_add(&d->file, b->data.p, b->data.n);
        /* the bytes are not kept twice */
        free(b->data.p);
        memset(&b->data, 0, sizeof b->data);
    }
    bytes_add(&d->file, end_block, sizeof end_block);
    failed = failed || text.failed || crlf.failed || d->file.failed;
    free(text.p);
    free(crlf.p);
    if (failed) (void)snprintf(res->why, sizeof res->why, "no memory");
    else if (d->file.n > MON_DUMP_MAX_BYTES) {
        (void)snprintf(res->why, sizeof res->why, "the dump is larger than 32 MB");
        failed = true;
    }
    return failed ? -1 : 0;
}

const uint8_t *mon_dump_bytes(const MonDump *d, size_t *n)
{
    *n = d->file.n;
    return d->file.p;
}

int mon_dump_write_piece(MonDump *d, MonDumpResult *res)
{
    const size_t left = d->file.n - d->written;
    const size_t n = left < MON_DUMP_PIECE ? left : MON_DUMP_PIECE;
    if (n == 0) return 0;
    if (mon_file_host_append(d->path, d->written, d->file.p + d->written, n, res->why, sizeof res->why) != 0)
        return -1;
    d->written += n;
    return d->written < d->file.n ? 1 : 0;
}

void mon_dump_end(MonDump *d, MonDumpResult *res)
{
    if (!d || !d->path[0]) return;
    char why[200] = "";
    const bool complete = d->file.n && d->written == d->file.n && res->why[0] == '\0';
    if (!complete) {
        (void)mon_dump_host_delete(d->path);
        return;
    }
    (void)snprintf(res->name, sizeof res->name, "%s:" MON_DUMP_TYPE, d->name);
    Old *old = NULL;
    const int n = our_dumps(d->user, &old, why, sizeof why);
    unsigned have = 0;
    for (int i = 0; i < n; i++) have += old[i].complete ? 1u : 0u;
    const int64_t now = (int64_t)time(NULL);
    for (int i = 0; i < n; i++) {
        const bool too_many = old[i].complete && have > MON_DUMP_KEEP && strcmp(old[i].name, d->name) != 0;
        const bool cut_off = !old[i].complete && now - old[i].time > MON_DUMP_CUT_OFF_SECONDS;
        if (!too_many && !cut_off) continue;
        if (mon_dump_host_delete(old[i].path) == 0) {
            if (too_many) have--;
        } else {
            mon_log(MON_LOG_WARN, "an old dump (%s of user %s) could not be deleted", old[i].name, d->user);
        }
    }
    free(old);
}

/* ---- Reading --------------------------------------------------------------------------------------------- */

int mon_dump_file_open(MonDumpFile *f, const uint8_t *p, size_t n, char *why, size_t why_max)
{
    memset(f, 0, sizeof *f);
    f->p = p;
    f->n = n;
    size_t eol = 0;
    while (eol < n && eol < 40u && p[eol] != '\n') eol++;
    if (n < 9u || memcmp(p, "NDDUMP ", 7) != 0 || eol >= n || p[eol] != '\n') {
        (void)snprintf(why, why_max, "not a dump (the first line is not NDDUMP)");
        return -1;
    }
    if (p[7] != '1' || p[8] != ' ') {
        (void)snprintf(why, why_max, "a dump of another version than 1");
        return -1;
    }
    size_t at = 9, k = 0;
    while (at < eol && p[at] != ' ' && k < 3u) f->kind[k++] = (char)p[at++];
    size_t text = 0;
    unsigned digits = 0;
    if (at < eol && p[at] == ' ') at++;
    while (at < eol && isdigit(p[at]) && digits < 10u) {
        text = text * 10u + (size_t)(p[at++] - '0');
        digits++;
    }
    if (k == 0 || digits != 10u || at + 1u != eol || p[at] != '\r') {
        (void)snprintf(why, why_max, "the first line of the dump is damaged");
        return -1;
    }
    if (text < eol + 1u || text > n || n - text < 2u || p[text] != 0xFFu || p[text + 1u] != 0u) {
        (void)snprintf(why, why_max, "the dump is cut off, or the length of its text is damaged");
        return -1;
    }
    f->text_at = eol + 1u;
    f->text_end = text;
    f->pos = text + 2u;
    return 0;
}

int mon_dump_file_next(MonDumpFile *f, MonDumpBlock *b, char *why, size_t why_max)
{
    if (f->ended) {
        if (f->pos == f->n) return 0;
        (void)snprintf(why, why_max, "%zu bytes after the end of the dump", f->n - f->pos);
        return -1;
    }
    if (f->n - f->pos < 16u) {
        (void)snprintf(why, why_max, "the dump is cut off (no END block)");
        return -1;
    }
    const uint8_t *h = f->p + f->pos;
    memset(b, 0, sizeof *b);
    memcpy(b->name, h, 4);
    for (int i = 0; i < 4; i++) {
        if (h[i] < 0x20u || h[i] >= 0x7Fu) {
            (void)snprintf(why, why_max, "damaged: no block name at byte %zu", f->pos);
            return -1;
        }
    }
    b->version = (uint16_t)((h[4] << 8) | h[5]);
    b->flags = (uint16_t)((h[6] << 8) | h[7]);
    b->length = get32(h + 8);
    if (b->length > f->n - f->pos - 16u) {
        (void)snprintf(why, why_max, "the dump is cut off inside block %s", b->name);
        return -1;
    }
    b->data = h + 16;
    b->crc_ok = crc32_of(b->data, b->length) == get32(h + 12);
    f->pos += 16u + (size_t)b->length;
    if (memcmp(b->name, "END ", 4) == 0) {
        f->ended = true;
        return mon_dump_file_next(f, b, why, why_max);
    }
    return 1;
}

int mon_dump_file_find(const MonDumpFile *f, const char *name, MonDumpBlock *b, char *why, size_t why_max)
{
    MonDumpFile g = *f; /* from the first block, wherever f stands */
    g.pos = f->text_end + 2u;
    g.ended = false;
    char padded[5];
    (void)snprintf(padded, sizeof padded, "%-4.4s", name);
    for (;;) {
        const int r = mon_dump_file_next(&g, b, why, why_max);
        if (r != 1) return r;
        if (memcmp(b->name, padded, 4) == 0) return 1;
    }
}

/* ---- SHELL-DUMPS and SHELL-DUMP ---------------------------------------------------------------------------- */

/* The line of the report that starts with key, after its padding. */
static void report_value(const MonDumpFile *f, const char *key, char *out, size_t size)
{
    const size_t len = strlen(key);
    size_t k = 0;
    size_t at = f->text_at;
    out[0] = '\0';
    while (at < f->text_end) {
        size_t e = at;
        while (e < f->text_end && f->p[e] != '\r' && f->p[e] != '\n') e++;
        if (e - at >= len && memcmp(f->p + at, key, len) == 0) {
            size_t v = at + len;
            while (v < e && f->p[v] == ' ') v++;
            while (v < e && k + 1u < size) out[k++] = (char)f->p[v++];
            out[k] = '\0';
            return;
        }
        at = e;
        while (at < f->text_end && (f->p[at] == '\r' || f->p[at] == '\n')) at++;
    }
}

int mon_dump_command(FILE *out, int argc, char **argv)
{
    char why[256] = "";
    const char *user = mon_config_get_current_user();
    if (argc < 2) {
        char upper[MON_USER_NAME_MAX];
        size_t k = 0;
        for (; user && user[k] && k < sizeof upper - 1u; k++) upper[k] = (char)toupper((unsigned char)user[k]);
        upper[k] = '\0';
        Old *old = NULL;
        const int n = our_dumps(upper, &old, why, sizeof why);
        if (n < 0) {
            fprintf(out, "%s\n", why);
            return 1;
        }
        for (int i = 0; i < n; i++) {
            uint8_t *p = NULL;
            size_t size = 0;
            char ended[80] = "", program[80] = "";
            if (mon_file_host_load(old[i].path, MON_DUMP_MAX_BYTES, &p, &size) == 0) {
                MonDumpFile f;
                if (mon_dump_file_open(&f, p, size, why, sizeof why) == 0) {
                    report_value(&f, "Ended", ended, sizeof ended);
                    report_value(&f, "Program", program, sizeof program);
                }
            }
            free(p);
            fprintf(out, "%s:" MON_DUMP_TYPE "  %zu bytes  %s  %s%s\n", old[i].name, size, program, ended,
                    old[i].complete ? "" : "  (cut off)");
        }
        if (n == 0) fprintf(out, "No dumps\n");
        free(old);
        return 0;
    }
    char upper[MON_USER_NAME_MAX], folder[512], path[600], name[20];
    size_t k = 0;
    for (; user && user[k] && k < sizeof upper - 1u; k++) upper[k] = (char)toupper((unsigned char)user[k]);
    upper[k] = '\0';
    /* NAME or NAME:DUMP, in the user's dump folder; nothing else is reached from here */
    k = 0;
    for (; argv[1][k] && argv[1][k] != ':' && k < sizeof name - 1u; k++)
        name[k] = (char)toupper((unsigned char)argv[1][k]);
    name[k] = '\0';
    if (!our_name(name, k) || (argv[1][k] && strcasecmp(argv[1] + k, ":" MON_DUMP_TYPE) != 0)) {
        char text[128]; /* as before the dump folder: SINTRAN's text for a file that is not there */
        fprintf(out, "%s\n", mon_error_text(MON_ERR_NO_SUCH_FILE_NAME, text, sizeof text));
        return 1;
    }
    if (mon_dump_host_folder(upper, false, folder, sizeof folder, why, sizeof why) != 0) {
        fprintf(out, "%s\n", why);
        return 1;
    }
    (void)snprintf(path, sizeof path, "%s/%s." MON_DUMP_TYPE, folder, name);
    uint8_t *p = NULL;
    size_t size = 0;
    MonDumpFile f;
    int rc = 1;
    struct stat st;
    if (stat(path, &st) != 0) {
        char text[128];
        fprintf(out, "%s\n", mon_error_text(MON_ERR_NO_SUCH_FILE_NAME, text, sizeof text));
    } else if (mon_file_host_load(path, MON_DUMP_MAX_BYTES, &p, &size) != 0) {
        fprintf(out, "%s could not be read\n", argv[1]);
    } else if (mon_dump_file_open(&f, p, size, why, sizeof why) != 0) {
        fprintf(out, "%s\n", why);
    } else {
        for (size_t i = f.text_at; i < f.text_end; i++) {
            if (p[i] != '\r') (void)fputc(p[i], out);
        }
        MonDumpBlock b;
        rc = 0;
        for (int more = 1; more == 1;) {
            more = mon_dump_file_next(&f, &b, why, sizeof why);
            if (more == 1 && !b.crc_ok) {
                fprintf(out, "Block %s is damaged\n", b.name);
                rc = 1;
            }
            if (more < 0) {
                fprintf(out, "%s\n", why);
                rc = 1;
            }
        }
    }
    free(p);
    return rc;
}
