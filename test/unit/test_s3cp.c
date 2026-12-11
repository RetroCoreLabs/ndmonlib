/*
 * test_s3cp.c - the S3CP parsing port (src/support/mon_s3cp.c) routine by routine, against NDInsight
 * tools/sintran-segment-carver/versions/L-VSX-500/re/command-processor/S3CP-PARSER/ (GPAR.md, CLPAR.md, LOOKUP.md and
 * the reader vectors of TEST-VECTORS.md, V52-V59). The typed-line vectors are in test_s3cp_vectors.c.
 *
 * SPDX-License-Identifier: MIT
 * Copyright (c) 2026 Ronny Hansen
 */
#include "support/mon_s3cp.h"
#include "support/mon_s3cp_cmdtable_gen.h"

#include <stdio.h>
#include <string.h>

static int s_failed = 0;

static void check(int ok, const char *what)
{
    printf("%s: %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok)
    {
        s_failed++;
    }
}

static S3cpLine s_l;
static S3cpOut s_o;

/* CLPAR on a line, the read position at its start (after the command word in real use). */
static int clpar(const char *line, const char *desc, size_t size)
{
    (void)s3cp_line_set(&s_l, line, false);
    return s3cp_clpar(&s_l, desc, size, false, &s_o);
}

static int gpar(const char *line, S3cpGparEntry e, const char *desc)
{
    (void)s3cp_line_set(&s_l, line, false);
    return s3cp_gpar(&s_l, e, desc, false, &s_o);
}

static void characters(void)
{
    check(s3cp_case('a') == 'A' && s3cp_case('}') == ']' && s3cp_case('{') == '[' && s3cp_case('~') == '~' &&
              s3cp_case('A') == 'A',
          "TCI/ETCI: a..} become A..] (027071B, 027170B)");
    check(s3cp_class('A') && s3cp_class('9') && s3cp_class('*') && !s3cp_class('-') && !s3cp_class(' ') &&
              !s3cp_class('('),
          "CLASS 035434B");
}

static void sinco(void)
{
    char w[64];
    size_t n;
    (void)s3cp_line_set(&s_l, "   ", false);
    check(s3cp_sinco_word(&s_l, w, sizeof w, &n) == S3CP_LINE_EMPTY, "SINCO: all spaces run nothing (051616B)");
    (void)s3cp_line_set(&s_l, " LIST-FILES", false);
    check(s3cp_sinco_word(&s_l, w, sizeof w, &n) == S3CP_WORD && n == 0, "SINCO: a leading space gives the empty word "
                                                                         "(051617B, V20)");
    (void)s3cp_line_set(&s_l, "cc(x)", false);
    check(s3cp_sinco_word(&s_l, w, sizeof w, &n) == S3CP_WORD && strcmp(w, "CC") == 0 && s_l.pos == 2,
          "SINCO: the word ends at '(' and it is left to be read (V13)");
    (void)s3cp_line_set(&s_l, "  (USER)PROG", false);
    check(s3cp_sinco_word(&s_l, w, sizeof w, &n) == S3CP_PAREN, "SINCO: a first '(' (051620B)");
}

static void comab(void)
{
    static const char *const t[] = {"LIST-FILES", "LIST-USERS", "CC", "COPY", "COPY-FILE"};
    size_t at = 99;
    check(s3cp_comab("", 0, t, 5, &at) == S3CP_RECORD_255, "COMAB: the empty word is record 255 (054073B)");
    check(s3cp_comab("L", 1, t, 5, &at) == S3CP_AMBIGUOUS, "COMAB: L fits two: AMBIGUOUS (V12)");
    check(s3cp_comab("LI*T-F", 6, t, 5, &at) == S3CP_FOUND && at == 0, "COMAB: * for one letter (V45)");
    check(s3cp_comab("COPY", 4, t, 5, &at) == S3CP_FOUND && at == 3, "COMAB: the exact COPY wins over COPY-FILE");
    check(s3cp_comab("LIST-FILES-X", 12, t, 5, &at) == S3CP_NONE, "COMAB: more parts than the name: none (V46)");
    check(s3cp_abl1("L-F", 3, "LIST-FILES") == 1 && s3cp_abl1("LIST-FILES", 10, "LIST-FILES") == 0 &&
              s3cp_abl1("LIST-FILEX", 10, "LIST-FILES") == -1,
          "ABL1: shortening, exact, no match");
}

static void gpar_tests(void)
{
    check(gpar(" 12", S3CP_SGPAR, "IONUMBER: ") == S3CP_OK && s_o.value == 10, "V57 D GPAR 12: octal 10 (036067B)");
    check(gpar(" 12D", S3CP_SGPAR, "IONUMBER: ") == S3CP_OK && s_o.value == 12, "GPAR 12D: decimal");
    check(gpar(" 19", S3CP_SGPAR, "IONUMBER: ") == S3CP_ERROR && s_o.err == 0337u && s_o.printed && !s_o.ends_caller,
          "V58 D GPAR 19: 337B NOT OCTAL NUMBER, SGPAR hands +0 back");
    check(gpar(" 5X", S3CP_GPAR_ENTRY, "IONUMBER: ") == S3CP_ERROR && s_o.err == 0174u && s_o.ends_caller,
          "V59 D GPAR 5X: 174B ILLEGAL PARAMETER, GPAR ends the caller (036257B)");
    check(gpar(" 5X", S3CP_XGPAR, "IONUMBER: ") == S3CP_ERROR && !s_o.printed, "XGPAR: no message");
    check(gpar(" -", S3CP_SGPAR, "IONUMBER: ") == S3CP_OK && s_o.value == 0, "GPAR: - alone is 0");
    check(gpar(" -5", S3CP_SGPAR, "IONUMBER: ") == S3CP_OK && s_o.value == -5, "GPAR: -5");
    check(gpar(" ,", S3CP_AGPAR, "IONUMBER: ") == S3CP_EMPTY && gpar(" ,", S3CP_SAGPA, "IONUMBER: ") == S3CP_EMPTY,
          "AGPAR, SAGPA: a comma is an empty parameter (035751B)");
    check(gpar("", S3CP_SGPAR, "IONUMBER: ") == S3CP_ASK && strcmp(s_o.question, "NUMBER: ") == 0,
          "GPAR: a CR asks the question (035741B)");
    (void)s3cp_line_set(&s_l, "  7 ", false);
    check(s3cp_gpar(&s_l, S3CP_SGPAR, "IONUMBER: ", true, &s_o) == S3CP_OK && s_o.value == 7,
          "GPAR: the answer line read from 035750B");
    check(gpar("myprog a,b", S3CP_GPAR_ENTRY, "SSSUBSYSTEM NAME: ") == S3CP_OK && strcmp(s_o.text, "MYPROG") == 0 &&
              s_l.pos == 6,
          "GPAR S: RECOVER's name from the line's start (035746B), up to the space");
    check(gpar(" A B", S3CP_SGPAR, "RRNAME: ") == S3CP_NOT_PORTED, "GPAR R: not ported, said so");
}

static void clpar_tests(void)
{
    char line[128];
    check(clpar("A_B", "SF", 16) == S3CP_ERROR && s_o.err == 021u, "V52 D SF: _ is 21B (045324B)");
    check(clpar("\"A\"", "SF", 16) == S3CP_OK && strcmp(s_o.text, "\"A\"") == 0, "V53 D SF: a quote is allowed");
    check(clpar("A:B", "SA", 16) == S3CP_ERROR && clpar("A:B", "SU", 16) == S3CP_OK && clpar("A*", "SF", 16) == S3CP_ERROR &&
              clpar("A*", "SS", 16) == S3CP_OK,
          "SA, SU, SF, SS character sets");
    check(clpar("ABCDEFGHIJKLMNOPQ", "SF", 16) == S3CP_ERROR && s_o.err == 044u &&
              clpar("ABCDEFGHIJKLMNOP", "SF", 16) == S3CP_OK,
          "S?: longer than T is 44B, exactly T is taken");
    (void)memset(line, 'A', 81);
    line[81] = '\0';
    (void)s3cp_line_set(&s_l, line, false);
    {
        bool missing;
        check(s3cp_clpar_text(&s_l, 'S', false, &s_o, &missing) == S3CP_OK && strlen(s_o.text) == 81u &&
                  s_l.pos == 82u,
              "V54 D 81 characters then CR: 81 kept, the CR thrown away (045204B)");
        check(s3cp_clpar_text(&s_l, 'S', false, &s_o, &missing) == S3CP_NOT_PORTED,
              "V54 D the next read is past the line end: not ported, said so");
    }
    check(clpar("+5", "ID", 8) == S3CP_ERROR && s_o.err == 023u && clpar("+5", "IB", 8) == S3CP_ERROR &&
              s_o.err == 024u,
          "V55 D +5: 23B / 24B");
    check(clpar("5B", "ID", 8) == S3CP_OK && s_o.value == 5 && clpar("10", "IB", 8) == S3CP_OK && s_o.value == 8 &&
              clpar("10D", "IB", 8) == S3CP_OK && s_o.value == 10,
          "I?: B and D suffixes, default by descriptor");
    check(clpar("9B", "ID", 8) == S3CP_ERROR && s_o.err == 024u, "V33 9B: NOT OCTAL NUMBER");
    check(clpar("12X", "ID", 8) == S3CP_ERROR && s_o.err == 023u, "V34 12X: NOT DECIMAL NUMBER");
    check(clpar("-3", "ID", 8) == S3CP_OK && s_o.value == -3 && clpar("-", "ID", 8) == S3CP_OK && s_o.value == 0,
          "V35 -3 is a number; - alone 0");
    check(clpar(",5", "ID", 8) == S3CP_OK && s_o.value == 0 && s_l.pos == 1u,
          "V31 a comma where the parameter starts: empty, 0, the comma taken");
    check(clpar("RWX", "AO", 8) == S3CP_OK && s_o.value == 023 && clpar("D", "AO", 8) == S3CP_ERROR &&
              clpar("RD", "AL", 8) == S3CP_OK && s_o.value == 021,
          "A?: access letters");
    check(clpar("A B,C", "X?", 16) == S3CP_OK && strcmp(s_o.text, "A B,C") == 0, "X: the rest of the line");
    check(clpar("A", "QQ", 16) == S3CP_BAD_DESCRIPTOR, "a bad descriptor (045077B)");
    check(clpar("", "SFFILE NAME: ", 16) == S3CP_ASK && strcmp(s_o.question, "FILE NAME: ") == 0,
          "a missing parameter at the terminal asks (046035B)");
    (void)s3cp_line_set(&s_l, "", true);
    check(s3cp_clpar(&s_l, "IDNUMBER: ", 8, false, &s_o) == S3CP_OK && s_o.value == 0,
          "V50 D a missing parameter in a job: empty, 0, nothing asked (046026B)");
    (void)s3cp_line_set(&s_l, "5 7", false);
    check(s3cp_clpar(&s_l, "IDNUMBER: ", 8, true, &s_o) == S3CP_OK && s_o.value == 5 && s_l.pos == 2u,
          "V51 D the answer 5 7: 5, the 7 left");
    (void)s3cp_line_set(&s_l, "", false);
    check(s3cp_clpar(&s_l, "IDNUMBER: ", 8, true, &s_o) == S3CP_OK && s_o.value == 0,
          "V56 D an empty answer: empty parameter, 0 (046072B)");
    check(clpar("x", "PXPASSWORD: ", 8) == S3CP_OK && s_o.value == 'X', "P?: the hash of one character");
    check(s3cp_is_s3fs("LIST-FILES") && s3cp_is_s3fs("CREATE-FILE") && !s3cp_is_s3fs("HELP") && !s3cp_is_s3fs("RT"),
          "3COMT word 1 = 177777B: the S3FS commands");
}

/* 3COMT as generated from the L07 carve (tools/gen_s3cp_cmdtable.py; its --check, ctest s3cp_cmdtable_check,
 * compares the files with 003-S3CP.bin when NDINSIGHT_DIR is set). The shape of the table, as the carve gives it
 * (NDInsight re/command-processor/COMMAND-PROCESSOR-CARVE-2026-12-03.md section 1). That the names and classes
 * are what lane 2 printed is test_command's and test_command_line's check against metadata/sintran_commands.txt. */
static void cmdtable(void)
{
    size_t mon_lists = 0, s3fs = 0, routines = 0, at_record = 0, bad_class = 0;
    for (size_t i = 0; i < S3CP_COMMAND_RECORDS; i++) {
        const S3cpCommandRecord *r = &s3cp_command_table[i];
        if (r->record == 052077u + 4u * i) at_record++;
        if (r->cls > 2u) bad_class++;
        if (r->kind == S3CP_KIND_ROUTINE) routines++;
        else if (r->kind == S3CP_KIND_S3FS) s3fs++;
        else {
            int listed = 0;
            for (size_t k = 0; k < S3CP_PARAM_LISTS; k++) listed |= s3cp_param_lists[k].address == r->kind;
            if (listed && r->routine < 0400u) mon_lists++;
        }
    }
    check(S3CP_COMMAND_RECORDS == 256u && at_record == 256u, "3COMT: 256 records of four words from 052077B");
    check(bad_class == 0u, "3COMT word 3: class 0, 1 or 2");
    check(mon_lists == 16u && routines + s3fs + mon_lists == 256u,
          "3COMT word 1: 16 one-call commands, each with a parameter list and a MON number below 400B");
    check(strcmp(s3cp_command_table[13].name, "STOP-SYSTEM") == 0 && strcmp(s3cp_command_table[14].name, "STOP-SYSTEM") == 0 &&
              strcmp(s3cp_command_table[65].name, "RESTART-SYSTEM") == 0 &&
              strcmp(s3cp_command_table[66].name, "RESTART-SYSTEM") == 0 &&
              strcmp(s3cp_command_table[124].name, "COLD-START") == 0 &&
              strcmp(s3cp_command_table[125].name, "COLD-START") == 0,
          "3COMT: STOP-SYSTEM 13/14, RESTART-SYSTEM 65/66, COLD-START 124/125");
    check(s3cp_command_table[255].name[0] == '\0' && s3cp_command_table[255].record == 054073u &&
              S3CP_COMMAND_NAMES == 252u,
          "3COMT: record 255 has the empty name; 252 names once each");
    check(s3cp_command_table[17].kind == 060227u && s3cp_command_table[17].routine == 0100u &&
              strcmp(s3cp_command_table[17].name, "RT") == 0 && s3cp_param_lists[0].count == 1u &&
              strncmp(s3cp_param_lists[0].text[0], "R RT-PROGRAM", 12) == 0,
          "3COMT record 17: RT, MON 100B, the list at 060227B with one prompt");
    check(s3cp_param_lists[S3CP_PARAM_LISTS - 1u].address == 060304u, "the last parameter list at 060304B");
}

int main(void)
{
    characters();
    sinco();
    comab();
    gpar_tests();
    clpar_tests();
    cmdtable();
    printf("s3cp: %d failed\n", s_failed);
    return s_failed == 0 ? 0 : 1;
}
