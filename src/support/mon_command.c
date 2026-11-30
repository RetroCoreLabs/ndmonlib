/*
 * mon_command.c - SINTRAN III commands carried out by ndmonlib, as measured under
 * SINTRAN III. See include/ndmon/mon_command.h for what each form does and where it was
 * measured (nd-lang docs/measurements/moncalls-m10-2026-11-30.md, probes MC41 to MC44).
 */

#include "ndmon/mon_command.h"
#include "ndmon/mon_file_table.h"
#include "ndmon/mon_path.h"
#include "ndmon/mon_log.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

/* A message as SINTRAN III printed it from 70B: an empty line first, then the text, each
 * line ended with CR LF (the lane-2 transcript of MC41 and MC42 shows the empty line). */
static void say(const char* text) {
    ConsoleIO* con = mon_file_table_get_console();
    const char* p;
    if (!con || !con->write_char) return;
    con->write_char(con->context, '\r');
    con->write_char(con->context, '\n');
    for (p = text; *p; p++) con->write_char(con->context, (unsigned char)*p);
    con->write_char(con->context, '\r');
    con->write_char(con->context, '\n');
}

static int not_measured(char* why, size_t why_max, const char* what) {
    if (why && why_max) snprintf(why, why_max, "%s", what);
    return MON_COMMAND_NOT_SUPPORTED;
}

static int is_upper_or_digit(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

int mon_command_create_file(const char* params, char* why, size_t why_max) {
    char name[64], type[8], pages[16], path[1024];
    size_t n = 0, t = 0, k = 0;
    const char* p = params ? params : "";
    FILE* f;

    while (*p == ' ') p++;
    if (*p == '"') {                     /* MC42: CREATE-FILE "M42A:DATA",0 */
        say("ILLEGAL CHARACTER IN PARAMETER");
        return MON_COMMAND_DONE;
    }
    /* A-Z and 0-9 (MC41); '-' after the first character too (nd-lang tests/moncall M70:
     * CREATE-FILE M70-A:DATA,0 made the file, SINTRAN III VSX/500 L, ND-500 and ND-100) */
    while (is_upper_or_digit(*p) || (n > 0 && *p == '-')) {
        if (n + 1 >= sizeof name) return not_measured(why, why_max, "a file name this long");
        name[n++] = *p++;
    }
    name[n] = '\0';
    if (n == 0) return not_measured(why, why_max, "CREATE-FILE without a file name, or a name "
                                                  "that starts with a character other than A-Z, 0-9 or \"");
    if (*p == ':') {
        p++;
        while (*p >= 'A' && *p <= 'Z') {
            if (t + 1 >= sizeof type) return not_measured(why, why_max, "a file type this long");
            type[t++] = *p++;
        }
        if (t == 0) return not_measured(why, why_max, "a file type that is not A-Z");
    }
    type[t] = '\0';
    if (t == 0) strcpy(type, "DATA");    /* MC41: CREATE-FILE M41C,0 made M41C:DATA */
    if (*p != ',') return not_measured(why, why_max, "CREATE-FILE with a name character other "
                                                     "than A-Z or 0-9, or without the page count");
    p++;
    while (*p && *p != ',' && *p != ' ') {
        if (k + 1 >= sizeof pages) return not_measured(why, why_max, "a page count this long");
        pages[k++] = *p++;
    }
    pages[k] = '\0';
    if (*p) return not_measured(why, why_max, "CREATE-FILE with more than two parameters");
    if (k == 0) return not_measured(why, why_max, "CREATE-FILE with an empty page count");
    for (k = 0; pages[k]; k++) {
        if (pages[k] < '0' || pages[k] > '9') {
            say("NOT DECIMAL NUMBER");       /* MC44: CREATE-FILE M44A:DATA,X */
            return MON_COMMAND_DONE;
        }
    }

    if (mon_translate_path(name, type, path, sizeof path) != 0)
        return not_measured(why, why_max, "a file name ndmonlib cannot place on the host");
    if (access(path, F_OK) == 0) {       /* MC41 step 5 */
        say("FILE ALREADY EXISTS");
        return MON_COMMAND_DONE;
    }
    /* MC41: indexed (0 pages) and contiguous (3 pages) files both hold 0 bytes; a host file
     * has no pages, so the page count is not kept. */
    f = fopen(path, "wb");
    if (!f) return not_measured(why, why_max, "the host could not make the file (no answer of "
                                              "SINTRAN III is known for that)");
    fclose(f);
    mon_log(MON_LOG_DEBUG, "CREATE-FILE %s:%s,%s -> %s", name, type, pages, path);
    return MON_COMMAND_DONE;
}

int mon_command_run(const char* line, char* why, size_t why_max) {
    const char* p = line ? line : "";
    const char* verb;
    size_t vlen;

    while (*p == ' ') p++;
    verb = p;
    while (*p && *p != ' ' && *p != ',') p++;
    vlen = (size_t)(p - verb);
    while (*p == ' ') p++;
    /* The two spellings measured (MC41). SINTRAN's abbreviation rule would take more, but
     * which of them are ambiguous depends on the whole command table, which is not here. */
    if ((vlen == 11 && strncmp(verb, "CREATE-FILE", 11) == 0) ||
        (vlen == 6 && strncmp(verb, "CRE-FI", 6) == 0)) {
        return mon_command_create_file(p, why, why_max);
    }
    if (why && why_max) snprintf(why, why_max, "the command '%.*s' is not one ndmonlib carries out",
                                 (int)(vlen > 40 ? 40 : vlen), verb);
    return MON_COMMAND_NOT_SUPPORTED;
}
