/*
 * mon_binary.c - LOAD-BINARY, PLACE-BINARY and GOTO-USER: S3CP's binary reader and GOTO-USER's
 * number, ported from the L07 carve (NDInsight tools/sintran-segment-carver/versions/L-VSX-500/re,
 * 003-S3CP.dis: LOAD 071001B, PLACE 071003B, the number reader 070761B, the word reader 070750B,
 * GOTO-USER 070541B). What each step prints was measured on lane 2, SINTRAN III VSX/500 L
 * (nd-lang docs/measurements/load-place-goto-2026-12-10.md, command files LBP1 and LBP2).
 *
 * The memory itself belongs to the host (the terminal's ND-100 memory): this file reads the file,
 * prints what S3CP prints and leaves a MonBinary saying which words go where and where to start.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "ndmon/mon.h"
#include "ndmon/mon_command.h"
#include "ndmon/mon_command_line.h"
#include "ndmon/mon_error_text.h"
#include "ndmon/mon_errors.h"
#include "ndmon/mon_file_table.h"
#include "ndmon/mon_session.h"
#include "mon_binary.h"
#include "mon_command_priv.h"
#include "mon_s3cp.h"

static MonBinary s_binary;

const MonBinary* mon_command_binary(void) {
    return s_binary.place || s_binary.start ? &s_binary : NULL;
}

static void binary_clear(void) {
    free(s_binary.words);
    memset(&s_binary, 0, sizeof s_binary);
}

/* The file's bytes, read in order as MON 1B INBT gives them to S3CP. */
typedef struct Bytes {
    const uint8_t* p;
    size_t n, at;
} Bytes;

/* -1 at the end of the file (INBT's error return, 070745B -> 071121B: ERMSG, CLOSE) */
static int next_byte(Bytes* b) {
    return b->at < b->n ? b->p[b->at++] : -1;
}

/* 070761B: a number of six octal digits. Bit 7 is taken off each byte (BSET ZRO 70); a byte that
 * is no digit 0-7 is passed over (AAA -60, JAN; SAT 7, SKP IF DT GRE SA); D := D * 8 + digit; the
 * loop counts six digits (SAX -6 ... JNC). So "1000/" gives no number of its own: its digits run on
 * into the next ones (measured: four-digit preamble words gave END OF FILE on lane 2, LBP1). */
static int read_number(Bytes* b, uint16_t* value) {
    uint16_t d = 0;
    for (int digits = 0; digits < 6;) {
        const int c = next_byte(b);
        if (c < 0) return -1;
        const int v = (c & 0177) - '0';
        if (v < 0 || v > 7) continue;
        d = (uint16_t)(d * 8u + (unsigned)v);
        digits++;
    }
    *value = d;
    return 0;
}

/* 070750B: a word, its high byte first */
static int read_word(Bytes* b, uint16_t* w) {
    const int hi = next_byte(b);
    if (hi < 0) return -1;
    const int lo = next_byte(b);
    if (lo < 0) return -1;
    *w = (uint16_t)((hi << 8) | lo);
    return 0;
}

/* CR LF, the error text, CR LF, CR LF: END OF FILE, NO SUCH FILE NAME, AMBIGUOUS FILE NAME on lane 2 */
static int refuse_framed(uint32_t code) {
    mon_print_error_text(code);
    mon_command_put_text("\r\n");
    return MON_COMMAND_DONE;
}

static int not_measured(char* why, size_t why_max, const char* text) {
    if (why && why_max) snprintf(why, why_max, "%s", text);
    return MON_COMMAND_NOT_SUPPORTED;
}

static int binary_read_host(const char* path, bool load, char* why, size_t why_max);

int mon_binary_read(const char* spec, bool load, char* why, size_t why_max) {
    char path[1024];
    binary_clear();
    /* Lane 2: an empty answer to FILE NAME: of LOAD-BINARY and PLACE-BINARY gave AMBIGUOUS FILE NAME
     * (the file layer stops an empty name by name for other commands; this one was measured). */
    if (!spec || spec[0] == '\0') return refuse_framed(MON_ERR_AMBIGUOUS_FILE_NAME);
    /* 071013B-071016B: MON 50B with access 1 (read), the default type :BPUN. Lane 2: LBA found
     * LANE2's LBA:BPUN, LBA:SYMB NO SUCH FILE NAME, an empty name AMBIGUOUS FILE NAME, SYSTEM read
     * (LANE2)LBA. */
    /* LOAD-BINARY: a name only SYSTEM has loads SYSTEM's file (lane 2, bp53); PLACE-BINARY of such a
     * name was not measured, so it keeps the stop by name. */
    const int r = load ? mon_file_host_path_open_lookup(spec, "BPUN", 1u, path, sizeof path, why, why_max)
                       : mon_file_host_path_read(spec, "BPUN", path, sizeof path, why, why_max);
    if (r == MON_FILE_DELETE_STOP) return MON_COMMAND_NOT_SUPPORTED;
    if (r == MON_ERR_NO_SUCH_FILE_NAME || r == MON_ERR_AMBIGUOUS_FILE_NAME) return refuse_framed((uint32_t)r);
    /* LOAD-BINARY (RONNY)FS as SYSTEM, FS public NONE: CR LF NOT READ ACCESS CR LF CR LF (lane 2, boot 19) */
    if (load && r == 0111) return refuse_framed((uint32_t)r);
    if (r != 0) {
        snprintf(why, why_max, "a file name with SINTRAN error %oB at MON 50B (not measured)", (unsigned)r);
        return MON_COMMAND_NOT_SUPPORTED;
    }
    return binary_read_host(path, load, why, why_max);
}

int mon_command_load_binary_path(const char* host_path, char* why, size_t why_max) {
    binary_clear();
    if (!host_path || host_path[0] == '\0') return not_measured(why, why_max, "no :BPUN file given");
    return binary_read_host(host_path, true, why, why_max);
}

/* The steps after the open (071013B-071016B): path is the host file the file layer gave. */
static int binary_read_host(const char* path, bool load, char* why, size_t why_max) {
    uint8_t* data = NULL;
    size_t n = 0;
    Bytes b;
    uint16_t w, start = 0, address, count, sum = 0, checksum;
    /* A FIFO, socket or device on the host has no SINTRAN III form: refused by name, as 50B refuses
     * one (mon_50B_OpenFile.c), before anything tries to read it. Asked through the host's file entry
     * (mon_hf_stat), as the read below is: a file the host serves from a disc image (an entered floppy in
     * sintranx) has no copy in the host's own file system, and a raw stat() refused it (application lane,
     * sintranx m10, N10-SIMULA-O from ND-10058O). */
    MonHostStat st;
    if (mon_hf_stat(path, &st) != 0)
        return not_measured(why, why_max, "the host could not tell what the :BPUN file is");
    if (!st.exists) return not_measured(why, why_max, "the :BPUN file the lookup found is not there on the host");
    if (!st.is_plain)
        return not_measured(why, why_max, "the :BPUN file is not a plain file on the host (a FIFO, a socket or a device)");
    if (mon_file_host_load(path, 1u << 20, &data, &n) != 0)
        return not_measured(why, why_max, "a :BPUN file the file layer could not read");
    b.p = data;
    b.n = n;
    b.at = 0;
    /* GOTO-USER's default before this command: kept when the block ends short (see below) */
    const bool goto_known_before = mon_session()->goto_known;
    const uint16_t goto_before = mon_session()->goto_address;
    if (load) {
        /* 071026B-071033B: numbers until 125001B (JMP I *+1), then the start address */
        do {
            if (read_number(&b, &w) != 0) goto end_of_file;
        } while (w != 0125001u);
        if (read_number(&b, &start) != 0) goto end_of_file;
        /* 071034B CHKAD on the start address: which addresses it refuses was not measured; every
         * address of the 64K-word bank was tried by none of the probes but 100B-300B. */
        mon_session()->goto_known = true;   /* 071035B-071036B: 144330B := the start */
        mon_session()->goto_address = start;
    }
    /* 071050B-071056B: bytes until '!' (bit 7 off) */
    for (;;) {
        const int c = next_byte(&b);
        if (c < 0) goto end_of_file;
        if ((c & 0177) == '!') break;
    }
    if (read_word(&b, &address) != 0 || read_word(&b, &count) != 0) goto end_of_file;
    /* 071061B, 071066B: CHKAD on the first and the last address - not measured (see above) */
    /* A count word of 0 is 65536 words: BACKUP-SYSTEM-B:BPUN has count 0 and exactly 65536 words and
     * its checksum after it, and LOAD-BINARY started it on lane 2 (nd-lang
     * docs/measurements/bpun-start-s98-2026-12-13.md). The word loop in S3CP was not read. */
    const uint32_t words = count ? count : 65536u;
    s_binary.words = malloc((size_t)words * sizeof(uint16_t));
    if (!s_binary.words) {
        free(data);
        return not_measured(why, why_max, "no memory for the block");
    }
    uint32_t got = 0;
    for (; got < words; got++) {
        if (read_word(&b, &w) != 0) break;
        s_binary.words[got] = w;
        sum = (uint16_t)(sum + w);
    }
    if (got < words || read_word(&b, &checksum) != 0) {
        /* The file ends inside the block, in a word, or before the checksum. Lane 2 (nd-lang
         * docs/measurements/bpun-short-block-2026-12-14.md, probes LBT LBO LBK LBW, and
         * CONFIGURATIO-C08, INSTRUCTION-B, MEMTOF-2326A, RONNY): LOAD-BINARY and PLACE-BINARY
         * print END OF FILE framed as the others, the words read so far ARE in memory (GOTO-USER
         * 100 ran them; the words after them kept what was there), nothing is started, and an
         * empty GOTO-USER afterwards ran from the address it had before, not from the start in
         * the preamble. S3CP writes 144330B at 071035B before the block (L07 carve); why the
         * measured default stays the old one was not read in the code. */
        free(data);
        if (load) {
            mon_session()->goto_known = goto_known_before;
            mon_session()->goto_address = goto_before;
        }
        s_binary.place = got > 0;
        s_binary.address = address;
        s_binary.count = got;
        mon_print_error_text(MON_ERR_END_OF_FILE);
        mon_command_put_text("\r\n");
        return s_binary.place ? MON_COMMAND_BINARY : MON_COMMAND_DONE;
    }
    free(data);
    s_binary.place = true;
    s_binary.address = address;
    s_binary.count = words;
    if (checksum != sum) {
        /* 071101B-071106B: B-200 := 0 (no start), the text 031353B. Lane 2: PLACE-BINARY LBC
         * printed CHECKSUM ERROR and GOTO-USER 100 then ran the block's words. */
        mon_command_put_text("CHECKSUM ERROR\r\n");   /* LOAD-BINARY LBC the same, and no start */
        return MON_COMMAND_BINARY;
    }
    if (load) {
        s_binary.start = true;
        s_binary.start_address = start;
    } else {
        mon_command_put_text("\r\n");   /* PLACE-BINARY LBB: CR LF, then @ */
    }
    return MON_COMMAND_BINARY;

end_of_file:
    free(data);
    binary_clear();
    return refuse_framed(MON_ERR_END_OF_FILE);
}

int mon_binary_goto(const char* text, char* why, size_t why_max) {
    S3cpLine line;
    S3cpOut o;
    char typed[S3CP_LINE_MAX];
    binary_clear();
    /* 070543B-070547B: AGPAR (035705B) with the descriptor at 033422B, "IO" + "NUMBER (OCT):": an octal
     * integer. The separator before the parameter is the one character GPAR takes first. */
    snprintf(typed, sizeof typed, " %s", text ? text : "");
    if (!s3cp_line_set(&line, typed, false)) return not_measured(why, why_max, "GOTO-USER with a parameter this long");
    const int r = s3cp_gpar(&line, S3CP_AGPAR, "IONUMBER (OCT): ", false, &o);
    if (r == S3CP_NOT_PORTED) return not_measured(why, why_max, o.why);
    if (r == S3CP_ERROR) {
        /* Lane 2: GOTO-USER X ILLEGAL PARAMETER, GOTO-USER 8 NOT OCTAL NUMBER, each CR LF text CR LF CR LF */
        return refuse_framed(o.err);
    }
    if (r == S3CP_OK) {
        /* the value return of 035705B (+1, 070547B); 16 bits: 200000 and -1 both ran on lane 2 */
        mon_session()->goto_known = true;
        mon_session()->goto_address = (uint16_t)o.value;
    } else if (r != S3CP_EMPTY) {
        return not_measured(why, why_max, "GOTO-USER: a GPAR answer not read");
    } else if (!mon_session()->goto_known) {
        /* The empty return (+0, 070546B) takes 144330B. Lane 2 always had a program started on the terminal
         * before (ND at boot, and a new log-in ran what was there); what 144330B holds when nothing of this
         * log-in wrote it was not measured. */
        return not_measured(why, why_max,
                            "GOTO-USER with no address before any program of this log-in (not measured)");
    }
    /* 070550B: the check at 042243B, and 070552B: bit 0 of 145602B set (no program placed) gives the text
     * at 031315B, COMMAND ILLEGAL WHEN CU...; neither was reached on lane 2, so the host refuses by name
     * when the terminal has no ND-100 memory of this log-in. */
    s_binary.start = true;
    s_binary.start_address = mon_session()->goto_address;
    return MON_COMMAND_BINARY;
}
