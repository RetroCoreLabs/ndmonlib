/*
 * MON 334B (220 decimal): GetErrorMessage (GETXM)
 *
 * Gets a SINTRAN III error message text. Appendix A shows the messages connected to each error
 * number. The error number is input. The program continues.
 *
 * - This monitor call is convenient for advanced use of the terminal screen. For example, you may
 *   output the error message in inverse video at the bottom line.
 * - Do not input error number 0.
 *
 * Parameters:
 *   [I] ErrorNo (INTEGER): the error number
 *   [O] Buffer (STRING): the text, ended by an apostrophe
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN) page 243.
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_calling_gen.h"
#include "mon_session.h"
#include "ndmon/mon_error_text.h"

#include <stdio.h>
#include <string.h>

/* The ND-500 entry the registry calls: the generated fetch (fewer than 2 arguments is 157B), the
 * work below, the generated return (Buffer written from the address of the second argument, on
 * success only). The ND-100 form (calling.nd100: A the number, X the buffer, skip, the text and an
 * apostrophe written byte by byte, A D T X as loaded) was measured with nd-lang probes MONGA and MONGF
 * (lane 2, 2026-12-10); it runs the same work part. */
MonResult mon_334B_GetErrorMessage(MonContext* ctx) {
    return mon_nd500_334B(ctx);
}

/* What SINTRAN III VSX/500 L gave a PLANC-500 program on the ND-5000 (nd-lang probes G334 and
 * G33A on lane 2, docs/measurements/moncall-334b-2026-12-01.md; the 128-byte buffer filled with
 * '+' before each call):
 *
 *   - every error number 0 to 400B, and 177777B: the normal return;
 *   - 1 to 377B: the text 64B WarningMessage prints for the number (all 256 the same as
 *     metadata/sintran_error_texts.txt), then an apostrophe;
 *   - a number 64B prints as "<number>" ERROR CODE OUTSIDE RANGE (1, 6, 10B, 11B, 13B to 20B,
 *     200B ...), and 0, 400B and 177777B: ERROR CODE OUTSIDE RANGE, without the number, then
 *     an apostrophe;
 *   - 401B, 4000B and 10000B: ERROR CODE OUTSIDE RANGE too; 1000B, 1001B, 7643B, 7644B and 7645B:
 *     the ND-500 texts of nd500_texts below (probes G33D and G33E, 2026-12-02; G33E printed the
 *     bytes). Other numbers above 400B were not measured and stop by name.
 *
 * SINTRAN wrote the first 64 bytes of the buffer and left the last 64. After the apostrophe its
 * 64 bytes hold what its own message buffer kept from earlier messages; ndmonlib writes the text
 * and the apostrophe only (ndmonlib docs/BUGS.md M30). */
static const struct { uint32_t code; const char* text; } nd500_texts[] = {
    {01000, "ND-500(0) error:  ND-500(0) open file table is full"},
    {01001, "ND-500(0) error:  File is neither contiguous nor magnetic tape"},
    {07643, "ND-500(0) trap:   Instruction sequence error"},
    {07644, "ND-500(0) trap:   Protect violation"},
    {07645, "ND-500(0) trap:   Trap handler missing"},
    {02000, "ND-500(0) error:  ND-500(0) timeout"},   /* from the ND-100, probe MONGF k (2026-12-10) */
};

/* From an ND-100 program, every number above 377B that 64B was measured with, and 1101B, 1102B,
 * 1777B, 7577B, 77777B (nd-lang probes MON3H and MON3I on lane 2, 2026-12-11,
 * docs/measurements/moncall-334b-above-377b-nd100-2026-12-11.md): the bytes SINTRAN wrote into the
 * buffer, as written - up to and with the apostrophe, or 64 bytes with no apostrophe where the text
 * is longer (1002B, 1600B ...). Data: metadata/sintran_334b_texts_high.txt. 7600B to 7604B are not
 * in it: after "ND-500(0) trap:   " SINTRAN wrote bytes of its own memory (ndmonlib BUGS.md M47). */
static const struct { uint32_t code; const char* bytes; } nd100_high[] = {
#include "../support/mon_334b_text_high.inc"
};

static const char* nd100_high_bytes(uint32_t code) {
    size_t lo = 0, hi = sizeof nd100_high / sizeof nd100_high[0];
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        if (nd100_high[mid].code == code) return nd100_high[mid].bytes;
        if (nd100_high[mid].code < code) lo = mid + 1;
        else hi = mid;
    }
    return NULL;
}

/* From an ND-100 program SINTRAN copies whole words of its text, ((apostrophe index + 1) >> 1) + 1 of them (the copy
 * at 107526B-107574B of the L07 carve of 025-S3IRPIT), so 0, 1 or 2 bytes follow the apostrophe: the bytes after the
 * text in its text table (segment 014-S3ERRP), not left-overs of an earlier call. Measured for every number 1 to 377B
 * and every number of metadata/sintran_334b_texts_high.txt (nd-lang probes MONH2, MONH3 on lane 2, 2026-12-23), 0 and
 * 177777B (MONGA). The same text can have two tails (Unknown: ND for 1065B, PT for 2300B: SINTRAN keeps it in more
 * than one place), so they are kept by number. Data: metadata/sintran_334b_tails.txt (ndmonlib BUGS.md M30). */
static const struct
{
    uint32_t code;
    uint8_t n;
    uint8_t bytes[2];
} nd100_tail[] = {
#include "../support/mon_334b_tail.inc"
};

/* The tail of `code` after text and apostrophe at a->Buffer[0..*len-1], added; 0, or -1 when the number's tail was
 * not measured or would not fit in the 64 bytes (why set). */
static int nd100_add_tail(MonArgs_334B *a, uint32_t code, char *why, size_t whyn)
{
    size_t lo = 0, hi = sizeof nd100_tail / sizeof nd100_tail[0];
    while (lo < hi)
    {
        const size_t mid = lo + (hi - lo) / 2;
        if (nd100_tail[mid].code == code)
        {
            if (a->Buffer_len + nd100_tail[mid].n > sizeof a->Buffer)
                break;
            memcpy(a->Buffer + a->Buffer_len, nd100_tail[mid].bytes, nd100_tail[mid].n);
            a->Buffer_len += nd100_tail[mid].n;
            return 0;
        }
        if (nd100_tail[mid].code < code)
            lo = mid + 1;
        else
            hi = mid;
    }
    snprintf(
        why, whyn,
        "GetErrorMessage (334B) from an ND-100 program for error number %oB: the bytes SINTRAN III "
        "writes after the apostrophe were not measured",
        (unsigned)code);
    return -1;
}

/* Whether SINTRAN's GETXM (MON 334) takes the number's text from one of its tables. Read in the L07 carve of
 * 025-S3IRPIT at 107322B-107523B and in the NPL source (RP-P2-MONCALLS.NPL, SUBR GETXM): below ER0 (20B) ERSTB,
 * below ERM (400B) ERTAB, 3200B-3230B XRTAB, 1000B-1077B ND5T1, 2000B-2377B ND5T2, 7600B-7651B TRAPT,
 * 101400B-101477B OCTOT, 150700B-150777B NDIXT. Any other number gets the default ERTAB(0), ERROR CODE OUTSIDE
 * RANGE (segment 014-S3ERRP at 36110B), and the normal return. All 1354 numbers above 377B measured from the
 * ND-100 that are in none of these ranges gave that text (metadata/sintran_334b_texts_high.txt). new-planc
 * docs/measurements/mon334-error-10033-carve-2026-12-27.md. */
static int getxm_in_a_range(uint32_t code)
{
    static const struct
    {
        uint32_t lo, hi; /* lo <= code < hi */
    } ranges[] = {
        {0u, 0400u}, {03200u, 03231u}, {01000u, 01100u}, {02000u, 02400u},
        {07600u, 07652u}, {0101400u, 0101500u}, {0150700u, 0151000u},
    };
    for (size_t k = 0; k < sizeof ranges / sizeof ranges[0]; k++)
        if (code >= ranges[k].lo && code < ranges[k].hi) return 1;
    return 0;
}

/* From an ND-100 program: whether the words the answer writes from X (the bytes in a->Buffer, two to a word) run
 * past 177777B. That was not measured (boot 704 had them end at 177712B), so the caller stops by name. */
static int nd100_past_end(const MonContext* ctx, const MonArgs_334B* a)
{
    if (!ctx->caller_nd100 || !mon_program()->call.valid) return 0;
    const uint32_t words = (a->Buffer_len + 1u) / 2u;
    return words > 0u && (uint32_t)mon_program()->call.x + words - 1u > 0177777u;
}

/* The stop for nd100_past_end. */
static MonResult nd100_stop_past_end(MonContext* ctx)
{
    mon_request_halt(ctx, "GetErrorMessage (334B) from an ND-100 program with a text that runs past 177777B: "
                          "what SINTRAN III writes there was not measured");
    return MON_ERROR;
}

MonResult mon_work_334B_GetErrorMessage(MonContext* ctx, MonArgs_334B* a) {
    char text[MON_ERROR_TEXT_MAX];
    const uint32_t code = a->ErrorNo;

    mon_log(MON_LOG_INFO, "MON 334B: IN: ErrorNo=%oB", (unsigned int)code);
    /* GETXM checks the buffer with CHLIM, 100B words from X (RP-P2-MONCALLS.NPL, SUBR GETXM), but on L07 a buffer
     * at 177701B, where 100B words would run past 177777B, was taken: lane 2 boot 704 (probe M253B) gave the skip
     * and wrote the text, apostrophe and tail at 177701B-177712B and nothing more. What SINTRAN writes when the text
     * itself runs past 177777B was not measured, so that case stops by name (nd100_past_end, below); any other
     * address outside the program's area is not checked here (BUGS M253). */
    if (ctx->caller_nd100 && code > 0377u && code != 0177777u) {
        const char* bytes = nd100_high_bytes(code);
        /* in none of GETXM's ranges: the default text; its tail is 177777B's, the same ERTAB(0) bytes */
        uint32_t tail_code = code;
        if (!bytes && !getxm_in_a_range(code)) {
            bytes = "ERROR CODE OUTSIDE RANGE'";
            tail_code = 0177777u;
        }
        if (!bytes) {
            char reason[160];
            snprintf(reason, sizeof reason,
                     "GetErrorMessage (334B) from an ND-100 program for error number %oB: %s", (unsigned)code,
                     (code >= 07600u && code <= 07604u)
                         ? "SINTRAN III wrote bytes of its own memory after the trap words (not modelled)"
                         : "not measured on SINTRAN III");
            mon_request_halt(ctx, reason);
            return MON_ERROR;
        }
        const size_t n = strlen(bytes);   /* at most 64: the buffer SINTRAN writes */
        memcpy(a->Buffer, bytes, n);
        a->Buffer_len = (uint32_t)n;
        if (memchr(bytes, '\'', n) != NULL)
        { /* cut at 64 bytes with no apostrophe: nothing follows */
            char why[192];
            if (nd100_add_tail(a, tail_code, why, sizeof why) != 0)
            {
                mon_request_halt(ctx, why);
                return MON_ERROR;
            }
        }
        if (nd100_past_end(ctx, a)) return nd100_stop_past_end(ctx);
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    const char* nd500_text = NULL;
    for (size_t k = 0; k < sizeof nd500_texts / sizeof nd500_texts[0]; k++)
        if (nd500_texts[k].code == code) nd500_text = nd500_texts[k].text;
    /* 402B to 777B: ERROR CODE OUTSIDE RANGE from the ND-100 (probe MONGF: 402B, 410B, 420B, 423B,
     * 424B, 425B, 430B, 500B and 777B all gave it, 2026-12-10). */
    /* From the ND-500 only the numbers measured on lane 2 are answered. 10033B was measured (boot 727, row MHR-LEDT2:
     * LED-FORTRAN-A01 on terminal type 2): the normal return and "ERROR CODE OUTSIDE RANGE'", GETXM's default. The byte
     * after the apostrophe was 0 there; ndmonlib writes the text and the apostrophe only, as for the other ND-500
     * numbers (BUGS M30). That every number in none of GETXM's
     * ranges gets the default from the ND-500 is NOT VALIDATED, so the numbers not measured still stop by name. */
    if (code > 0777u && code != 0177777u && code != 04000u && code != 010000u && code != 010033u && !nd500_text) {
        char reason[128];
        snprintf(reason, sizeof reason,
                 "GetErrorMessage (334B) for error number %oB was not measured on SINTRAN III", (unsigned)code);
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
    /* a number with no text of its own gets the words alone (64B prints the number before them) */
    const char* out = "ERROR CODE OUTSIDE RANGE";
    if (nd500_text) {
        out = nd500_text;
    } else if (mon_error_text_own(code)) {
        out = mon_error_text(code, text, sizeof text);
    }
    size_t n = strlen(out);
    memcpy(a->Buffer, out, n);
    a->Buffer[n] = '\'';
    a->Buffer_len = (uint32_t)n + 1u;
    if (ctx->caller_nd100)
    {
        char why[192];
        if (nd100_add_tail(a, code, why, sizeof why) != 0)
        {
            mon_request_halt(ctx, why);
            return MON_ERROR;
        }
        if (nd100_past_end(ctx, a)) return nd100_stop_past_end(ctx);
    }
    mon_set_success(ctx);
    return MON_SUCCESS;
}
