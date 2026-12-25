/*
 * MON 321B [UEADM/UEAdministrator] - User Environment administrator.
 *
 * NOT deprecated. The carve proves this is a live, complete handler in SINTRAN
 * L07: MCTAB[321B] = 065453B = UEADM, a real ~100-word worker in segment
 * 003-S3CP. The manual's "no longer supported" note (section 2.16) does not
 * match the carved bytes, and the ND Linker depends on the call succeeding.
 *
 * WHAT THE WORKER DOES (byte-anchored from
 *   NDInsight repository: tools/sintran-segment-carver/versions/L-VSX-500/
 *   re/mon-analysis/321B-UEAdministrator/321B-UEAdministrator.ASM
 * and segment 003-S3CP, all addresses octal):
 *
 *   - Reads a sub-function SELECTOR from param[12] and range-checks it to
 *     [1..8] (065461-065467: SAT 1 / SKP IF DA GRE ST ... SAT 10 /
 *     SKP IF DT LST SA). Out of range -> A := 201B (065470 LDA 124 is
 *     P-relative: the word at 065614B, 000201B) and the non-skip (error) return.
 *     From an ND-500 program SINTRAN III gave ERRCODE -2 and left the function
 *     word alone (nd-lang probe G321F, lane 2); see the code below.
 *   - Takes a reservation/critical-section lock via CCBRS (065507 JPL I 111 ->
 *     030130B) - IOF/ION bracket, MST PID, MIN - purely to serialise access.
 *   - Reads a per-user record (stride 074B = 60 words) from a resident table
 *     whose base and mapping descriptor sit at absolute low memory 004321B /
 *     004320B (065527 MPY 74 / ADD I 74 / LDT I 73 / LDATX). NO file I/O: the
 *     worker body 065453B-065747B contains no MON/OPEN/RFILE opcode, and the
 *     User-Environment subsystem reads no UE-ERMSG / message-text file here.
 *   - Dispatches an 8-arm computed jump (065600 LDA ,B -170 / RADD SA DP, arms
 *     at 065602B + selector). For SELECTOR 1 the arm at 065603B (JMP I 32 ->
 *     ptr@065635 = 066455B) runs the routine at 066455B, which funnels to the
 *     shared success epilogue at 066644B. That epilogue's only success/error
 *     distinction is `066644 MIN ,B -167`, a SKIP-RETURN => the MON returns
 *     with the ERROR (K) flag CLEAR. The error branch instead writes a code
 *     into the selector slot and takes the non-skip return.
 *
 * THE LINKER'S WRAPPER (nd500x docs/HELP-CRASH-ADVANCED-CMD-REGISTRATION.md,
 * section "MON 321B in the linker", decoded from the bytes of linker-b01.dom):
 * B004D366 zeroes its result slot, calls 321B with three arguments at
 * B004D37A, and on K set (B004D383 if-kgo) returns without reloading W1, so
 * the caller gets whatever the call left in W1. HELP makes three calls
 * (functions 1, 1, 2) with arguments 1, 0, 48; the full REFER-ENTRY makes none.
 * The old stub answered every call with K set and 124. That was wrong, but it
 * was not the cause of HELP's trap at B0036975 (see below).
 *
 * ND-500 CALL SHAPE (observed live): 3 by-reference args. arg[0] = the
 * function (1 or 2 in the linker HELP), arg[1] and arg[2] operands. The full
 * ND-100 param block ([10],[17],[32],[44]...) has no ND-500 counterpart here;
 * the linker uses a reduced 3-word contract with functions 1 and 2 only.
 *
 * EMULATION CONTRACT (byte-proven parts marked):
 *   - functions 1 and 2 -> SUCCESS, K flag CLEAR, the record moved as measured
 *     below (G321J to G321M); functions 3 to 8 stop by name.  [measured]
 *   - function above 8 (unsigned, -1 too) -> the normal return, W1 174B,
 *     nothing written (direct call, probe G321N); function 0 with a
 *     descriptor: W1 201B, nothing written (probe G321P).     [measured]
 *   - w1 on success: the ND-100 worker leaves A = the param-block base and
 *     conveys its real result via the skip-return, not via A. The linker's
 *     wrapper pre-zeroes its result slot, so we return w1 = 0 ("no error").
 *                                                              [inference]
 *
 * THE LINKER HELP CRASH IS NOT 321B. Measured in nd500x (its
 * docs/HELP-CRASH-ADVANCED-CMD-REGISTRATION.md, section "MON 321B in the
 * linker", which replaces the deleted 321B carve-question note): the trap at
 * B0036975 is the same, at the same instruction count, whether UEADM returns
 * an error or success, and the wrapper never dereferences UEADM's return. The
 * cause is a command-table entry (41) the advanced-mode registration leaves
 * unfilled; that document has the evidence. This handler answers the linker's
 * calls as SINTRAN III does: functions 1 and 2 as measured (BUGS.md M42),
 * functions 3 to 8 stop by name.
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN); carve L-VSX-500.
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_calling_gen.h"
#include "mon_terminal_state.h"
#include "mon_session.h"
#include "mon_device_records.h"
#include "mon_file_table.h"   /* is_terminal, mon_logical_device_defined */
#include "mon_xat.h"   /* mon_json_load_file, mon_json_save_file */
#include "cJSON.h"

#include <stdio.h>
#include <string.h>

/* The UE table's size and its loader, defined below with the ND-100 work part; the ND-500 entry uses them too. */
#define UE_TABLE_WORDS 037u
static int ue_table_load(uint16_t table[UE_TABLE_WORDS], const char **why);

MonResult mon_321B_UEAdministrator(MonContext* ctx) {
    /* Sub-function selector = param[12] on ND-100, arg[0] on ND-500. The linker
     * always passes 1. If the caller supplied no argument at all, treat it as
     * the in-range default rather than faulting. */
    uint32_t selector = (ctx->arg_count >= 1) ? mon_read_param_word(ctx, 0) : 1;

    mon_log(MON_LOG_DEBUG, MON_ID_321B ": IN: selector=%u (args=%u)",
            selector, ctx->arg_count);

    /* A function outside 1 to 8 from an ND-500 program. nd-lang probe G321F (functions 9, 0
     * and -1) saw the error return with ERRCODE -2, but through PLANC's MONITOR_CALL, which
     * gives -2 for 321B with any function and never calls SINTRAN III (probes G321G, G321H).
     * As a direct monitor call (nd-lang probe G321N on lane 2, 2026-12-11,
     * docs/measurements/moncall-321b-nd500-outside-2026-12-11.md; DEFINE-ENTRY UE 37000000321B P):
     * functions 9, 10, 100, 1000 and -1 gave the normal return (no error exit) with 174B as the
     * routine's value (W1), the arguments not written. The ND-100 worker puts 201B in A for the
     * same case (065470B LDA 124). Function 0: see below the descriptor. */
    if (selector > 8u) {
        if (ctx->set_i1) ctx->set_i1(ctx->cpu, 0174u);
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* Functions 3 to 8 from an ND-500 program. Every ND-500 program found that calls 321B
     * (nd500-dis of NC-A06, LINKER-B01, PLANC-500-G00, WP-500-N08, FORTRAN-500-K02,
     * LINKAGE-LOAD-H02, CAT-CAT5-B06, FILE-COMPARE, AUTOMAKE-500-C00, CONVERT-DOM-A03, LED)
     * calls it through one library routine, with function 1 or 2, user 0 and 48 bytes. So
     * functions 3 to 8 were not measured, and stop by name (BUGS.md M42). */

    /* Functions 1 and 2, measured with a direct `call 37000000321B, 3, function, user,
     * descriptor` (the form of WP-500-N08 at 0x0809D6DC) by nd-lang probes G321J, G321K,
     * G321L and G321M on SINTRAN III VSX/500 L (lane 2), as SYSTEM and as a user without
     * SYSTEM rights alike, with and without a User Environment log-in:
     *   - the third argument is a descriptor [byte count:4][area address:4];
     *   - the count is unsigned and cut at 48 (24 halfwords, the size of UEDAT): 50 and
     *     37777777777B moved 48 bytes, 0 moved nothing; no error return in any of these;
     *   - function 1 copies count bytes of UEDAT into the area (count 9 wrote 9 bytes, the
     *     rest of the area kept): all 0 for a user logged in without User Environment;
     *     after a UE log-in halfword 16B was 6 (bit 1 set);
     *   - function 2 copies count bytes from the area into UEDAT; the rest of UEDAT is kept
     *     (count 10 stored 5 halfwords) and the area is not written; function 1 then gives
     *     them back;
     *   - function 2 with an odd count: count 9 kept the low byte of halfword 4, count 1 put
     *     0 into the low byte of halfword 0 (G321M). No rule fits both, so it stops by name;
     *   - user 0 and user 1 are the caller's own record. Any other user was taken as a
     *     logical device number: 2 and 3 gave ERRCODE 311B THE SPECIFIED DEVICE IS NOT A
     *     TERMINAL, -1 gave 127B FILE NUMBER OUT OF RANGE, nothing read or written (the
     *     ND-100 worker sends a T other than 0 and 1 through LOGPH). Which numbers are
     *     terminals is not known here, so another user stops by name;
     *   - the area itself in place of a descriptor gave 153B ILLEGAL ADDRESS REFERENCE IN
     *     MONITOR CALL (its first word taken as the count, the second as the address). The
     *     context has no way to test an address, so that is not detected here (BUGS.md M42).
     * The record is the session's UEDAT, the same one the ND-100 path (MONQH) moves.
     * (The values G321F, G321G and G321H saw, ERRCODE -2, came from the Monitor Call
     * Package, which refuses 321B itself; they never reached SINTRAN III.) */
    if (ctx->arg_count < 3u || !ctx->read_word || !ctx->write_byte || !ctx->read_byte) {
        mon_request_halt(ctx, "UEAdministrator (321B) from an ND-500 program without the "
                              "descriptor argument was not measured"); /* BUGS.md M42 */
        return MON_ERROR;
    }
    const uint32_t user = ctx->read_word(ctx->cpu, ctx->arg_addresses[1]);
    if (user == 0xFFFFFFFFu) {
        mon_set_error(ctx, 0127); /* 127B FILE NUMBER OUT OF RANGE, nothing read or written (lane 2, BUGS.md M42) */
        return MON_ERROR;
    }
    if (user > 1u) {
        /* The same rule as the ND-100 worker's T (ue_other_device): a number that is no terminal but a device
         * ndmonlib knows gives 311B THE SPECIFIED DEVICE IS NOT A TERMINAL. Lane 2 gave it for 2 and 3, nothing
         * read or written (BUGS.md M42). A terminal's UE area, and any other number, were not measured from the
         * ND-500 and stop by name. */
        if (user <= 0177777u && !is_terminal(user) &&
            (mon_logical_device_defined(user) || mon_lane2_device_not_reserved(user))) {
            mon_set_error(ctx, 0311);
            return MON_ERROR;
        }
        mon_request_halt(ctx, "UEAdministrator (321B) from an ND-500 program for a terminal or a number that "
                              "is no known device, as the user: not measured"); /* BUGS.md M42 */
        return MON_ERROR;
    }
    const uint32_t desc = ctx->arg_addresses[2];
    uint32_t count = ctx->read_word(ctx->cpu, desc);
    const uint32_t area = ctx->read_word(ctx->cpu, desc + 4u);
    if (count > 2u * MON_UE_DATA_WORDS) {
        count = 2u * MON_UE_DATA_WORDS;
    }
    /* Function 0 with a descriptor (count 48 and count 0; nd-lang probe G321P on lane 2,
     * 2026-12-11): the normal return with 201B in W1, the area not written - the 201B the ND-100
     * worker gives for a function outside 1 to 8. With a plain integer in place of the descriptor
     * it gave 153B (G321N), the ILLEGAL ADDRESS REFERENCE answer of a bad descriptor, which is not
     * detected here (as for functions 1 and 2 above, BUGS.md M42). */
    if (selector == 0u) {
        (void)area;
        if (ctx->set_i1) ctx->set_i1(ctx->cpu, 0201u);
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    /* Functions 3 to 8 (no ND-500 program found calls them), measured with a direct call and a descriptor by nd-lang
     * probe M2G32 on lane 2 (SYSTEM, 2026-12-22, BUGS.md M42): every answer the normal return with the code in W1.
     *   function 7, count 64 and 48, nothing set: W1 0, the first 48 bytes 0 (twice);
     *   function 6, count 64: W1 0, 48 bytes of the UE table (023447B, then 0): the cut at 48 of functions 1 and 2;
     *   functions 3 and 4, count 2, a word with bit 1 set: W1 312B, the area not written (the ND-100 answer);
     *   function 8: W1 174B; the worker refuses it unless a word it saves is 2, which is not read: it stops by name.
     * Probe M2G33 (lane2-commands/M2G33.cmds, after PMOZP's ERROR 00 AT 5): function 7 gave 030060B 2 5, then 0 0 5;
     * function 5, count 64, with the words function 6 gave: W1 0, the area kept, function 6 the same after it.
     * Not measured, stopped by name: function 5 with other words, functions 3 and 4 with bit 1 clear, a count below
     * 48 for 6 and 7, and function 7 after a user break or with a code whose word 1 is 3. */
    if (selector > 2u)
    {
        uint8_t out[2u * MON_UE_DATA_WORDS];
        memset(out, 0, sizeof out);
        if ((selector == 6u || selector == 7u) && count == 2u * MON_UE_DATA_WORDS)
        {
            if (selector == 7u)
            {
                /* After a program that ended with an error (M2G33 after PMOZP): the code, 2, the address, then 0 to
                 * byte 48. Read again: 0 0 and the address (mon_last_error_take keeps it). A user break, or a code
                 * whose word 1 is 3, was not measured from an ND-500 program and stops. */
                const MonLastError *le = &mon_session()->last_error;
                const uint16_t rerpr = le->rerpr;
                uint16_t w[3] = {0u, 0u, 0u};
                if (le->user_break || le->unknown || le->break_unknown ||
                    (le->code != 0u && (int16_t)(le->code & 0177400u) <= 0))
                {
                    mon_request_halt(ctx, "UEAdministrator (321B) function 7 from an ND-500 "
                                          "program after a user break, "
                                          "or with a code of the second kind (word 1 3), was not "
                                          "measured"); /* BUGS.md M42 */
                    return MON_ERROR;
                }
                (void)mon_last_error_take(w);
                w[2] = rerpr;
                for (uint32_t i = 0; i < 3u; i++)
                {
                    out[2u * i] = (uint8_t)(w[i] >> 8);
                    out[2u * i + 1u] = (uint8_t)w[i];
                }
            }
            else
            {
                uint16_t table[UE_TABLE_WORDS];
                const char *bad = NULL;
                if (ue_table_load(table, &bad) != 0)
                {
                    mon_request_halt(ctx, bad);
                    return MON_ERROR;
                }
                for (uint32_t i = 0; i < MON_UE_DATA_WORDS; i++)
                {
                    out[2u * i] = (uint8_t)(table[i] >> 8);
                    out[2u * i + 1u] = (uint8_t)table[i];
                }
            }
            for (uint32_t i = 0; i < count; i++)
                ctx->write_byte(ctx->cpu, area + i, out[i]);
            if (ctx->set_i1)
                ctx->set_i1(ctx->cpu, 0u);
            mon_set_success(ctx);
            return MON_SUCCESS;
        }
        if ((selector == 3u || selector == 4u) && count >= 2u)
        {
            const uint16_t w = (uint16_t)(((uint16_t)ctx->read_byte(ctx->cpu, area) << 8) |
                                          ctx->read_byte(ctx->cpu, area + 1u));
            uint16_t table[UE_TABLE_WORDS];
            const char *bad = NULL;
            if (ue_table_load(table, &bad) != 0)
            {
                mon_request_halt(ctx, bad);
                return MON_ERROR;
            }
            if ((w & 2u) != 0u && table[0] == 023447u)
            {
                if (ctx->set_i1)
                    ctx->set_i1(ctx->cpu, 0312u); /* 312B NO TERMINATION HANDLING DEFINED, M2G32 */
                mon_set_success(ctx);
                return MON_SUCCESS;
            }
        }
        if (selector == 5u &&
            ctx->read_word(ctx->cpu, desc) == 64u) /* the count before the cut at 48 */
        {
            /* Function 5 with the words function 6 gave (M2G33 case 4): W1 0, the area kept, and function 6 then read
             * the same. Only that case was measured: the first 48 bytes equal to the table, the rest of the table 0. */
            uint16_t table[UE_TABLE_WORDS];
            const char *bad = NULL;
            int same = 1;
            if (ue_table_load(table, &bad) != 0)
            {
                mon_request_halt(ctx, bad);
                return MON_ERROR;
            }
            for (uint32_t i = 0; i < UE_TABLE_WORDS; i++)
            {
                const uint16_t w =
                    i < MON_UE_DATA_WORDS
                        ? (uint16_t)(((uint16_t)ctx->read_byte(ctx->cpu, area + 2u * i) << 8) |
                                     ctx->read_byte(ctx->cpu, area + 2u * i + 1u))
                        : 0u;
                if (w != table[i])
                    same = 0;
            }
            if (same)
            {
                if (ctx->set_i1)
                    ctx->set_i1(ctx->cpu, 0u);
                mon_set_success(ctx);
                return MON_SUCCESS;
            }
        }
        char why[160];
        snprintf(why, sizeof why,
                 "UEAdministrator (321B) function %u from an ND-500 program in this case "
                 "(count %u) was not measured",
                 (unsigned)selector, (unsigned)count);
        mon_request_halt(ctx, why); /* BUGS.md M42 */
        return MON_ERROR;
    }
    uint16_t words[MON_UE_DATA_WORDS];
    mon_ue_data_get(words);
    if (selector == 1u) {
        for (uint32_t i = 0; i < count; i++) {
            const uint16_t w = words[i / 2u];
            ctx->write_byte(ctx->cpu, area + i, (uint8_t)((i & 1u) ? w : (w >> 8)));
        }
    } else {
        if ((count & 1u) != 0u) {
            mon_request_halt(ctx, "UEAdministrator (321B) function 2 from an ND-500 program with an "
                                  "odd byte count is not built"); /* BUGS.md M42 */
            return MON_ERROR;
        }
        for (uint32_t i = 0; i < count; i += 2u) {
            words[i / 2u] = (uint16_t)(((uint16_t)ctx->read_byte(ctx->cpu, area + i) << 8) |
                                       ctx->read_byte(ctx->cpu, area + i + 1u));
        }
        mon_ue_data_put(words);
    }

    /* The worker's success epilogue at 066644B takes the skip return (K clear);
     * w1 = 0 (inference, see the contract above). */
    if (ctx->set_i1) {
        ctx->set_i1(ctx->cpu, 0);
    }
    mon_log(MON_LOG_INFO, MON_ID_321B ": OUT: selector %u handled (success)",
            selector);
    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* The ND-100 work part (the generated entry mon_nd100_321B: A the function, T the user, X the
 * area; the skip return). The worker UEADM in 003-S3CP, read with nd100-dis at base 030000B:
 *   065461B-065472B  the function from the saved A, 1 to 8; anything else puts 201B ILLEGAL
 *                    FUNCTION CODE into the saved A and returns at P+1 (065470B LDA 124 is
 *                    P-relative: the word at 065614B, 000201B; 124B is the displacement, not
 *                    the code, as the hand-written ND-500 entry above and the carve README read it).
 *   065550B-065561B  the saved T: 0 is made 1, and 1 goes straight to the function; any other
 *                    value goes through LOGPH (010376B) - another user's data, not read here.
 *   function 1       (arm 065603B -> 066455B) T 1: CPYTU (006512B) copies the 30B words of
 *                    UEDAT (145463B) to the address in the saved X.
 *   function 2       (066332B) T 1: 30B words from the address in the saved X into UEDAT.
 *   functions 3, 4  (065641B) one word from the address in the saved X (GET1L), and 17B;
 *                    bit 1 of it while word 0 of the UE table (065413B) is 023447B: 312B NO
 *                    TERMINATION HANDLING DEFINED into the saved A, the return at P+1 (065647B-065663B);
 *                    else T 1: function 3 sets the bits into UEFLG (145462B), function 4 clears them
 *                    (065676B-065733B), the skip.
 *   function 5       (066413B) 37B words from the saved X into UESCR (145513B), copied into the UE
 *                    table at 065413B in the segment, then MON 164B saves the segment.
 *   function 6       (066521B) the 37B words of the UE table through UESCR to the saved X (CPYTU).
 *   function 8       (065511B goes straight to 066552B) saves 45B words, then 174B ILLEGAL
 *                    PARAMETER unless a word of that area is 2 (066600B-066605B; not read which).
 * (nd100-dis prints a BSKP/BSET bit number times 10B: "BSKP ONE 10 DA" tests bit 1.)
 * D is not read on these paths. Measured on SINTRAN III VSX/500 L by nd-lang probe MONQH
 * (lane 2): functions 1 and 2 skip, A D T X come back unchanged, exactly 30B words are moved,
 * all 0 after log in, and a write is read back (T 0 and T 1). Function 7 was measured with probes
 * MONTA to MONTC. Functions 3 to 6 and 8 with probes MONKA and MONKB (nd-lang
 * docs/measurements/moncall-321b-fn3-8-2026-12-09.md): function 6 gave 023447B and 36B words of 0,
 * word 37B untouched, the skip, A D T X unchanged, T 0 and T 1 the same; functions 3 and 4 skipped
 * with words 0, 1, 10B and 177775B and gave 312B at P+1 for 2 and 177777B, the word not written;
 * function 5 with the words function 6 gave skipped and function 6 then gave the same; function 8
 * gave 174B at P+1, the area not written. A T other than 0 and 1 was not measured and stops by
 * name. IN-CONV-XX-A03 and IN-LINK-XX-B01 call function 3 (T 0, X 124B) after functions 7, 1, 2.
 * UE-MENU-C00:PROG calls functions 8, 7, 1, 2 (153321B after SAA 10, SAA 7, SAA 1, SAA 2, each
 * with SAT 0 and SAX 110B, read from the words of the file). */

/* The UE table at 065413B in 003-S3CP, as function 6 gave it on lane 2 (MONKA case 1) and as the
 * carved segment holds it: 023447B, then 36B words of 0. */
static const uint16_t ue_table_carved[UE_TABLE_WORDS] = {023447u};

/* Function 5 changes the table and SINTRAN III saves the segment to the disc (MON 164B at 066445B), so
 * the change lasts over a restart: on lane 2 probe DEFF wrote word 36B as 1234B, function 6 then gave
 * it, and probe DEFG in a new boot of the same pack gave it too (nd-lang
 * docs/measurements/escape-function-2026-12-10.md section 4). Here the table lives in UE-TABLE.JSON in
 * the SINTRAN root, {"words": [37B numbers]}; with no such file it is the carved one. 0 when read;
 * -1 with why when the file is there but not a list of 37B whole numbers 0 to 177777B. */
#define UE_TABLE_FILE "UE-TABLE.JSON"
static int ue_table_path(char* path, size_t size) {
    const char* root = mon_system()->sintran_root;
    if (!root[0]) return -1;
    snprintf(path, size, "%s/" UE_TABLE_FILE, root);
    return 0;
}

static int ue_table_load(uint16_t table[UE_TABLE_WORDS], const char** why) {
    char path[MON_ROOT_PATH_MAX + 32];
    int missing = 0;
    memcpy(table, ue_table_carved, sizeof ue_table_carved);
    if (ue_table_path(path, sizeof path) != 0) return 0;
    cJSON* root = mon_json_load_file(path, &missing);
    if (!root) {
        if (missing) return 0;
        *why = "UE-TABLE.JSON in the SINTRAN root is not valid JSON";
        return -1;
    }
    const cJSON* words = cJSON_GetObjectItemCaseSensitive(root, "words");
    int ok = cJSON_IsArray(words) && cJSON_GetArraySize(words) == (int)UE_TABLE_WORDS;
    for (uint32_t i = 0; ok && i < UE_TABLE_WORDS; i++) {
        const cJSON* w = cJSON_GetArrayItem(words, (int)i);
        ok = cJSON_IsNumber(w) && w->valuedouble >= 0 && w->valuedouble <= 0177777 &&
             w->valuedouble == (double)(uint32_t)w->valuedouble;
        if (ok) table[i] = (uint16_t)w->valuedouble;
    }
    cJSON_Delete(root);
    if (!ok) {
        *why = "UE-TABLE.JSON in the SINTRAN root is not a list \"words\" of 37B whole numbers 0 to 177777B";
        return -1;
    }
    return 0;
}

static int ue_table_save(const uint16_t table[UE_TABLE_WORDS]) {
    char path[MON_ROOT_PATH_MAX + 32];
    char tmp[MON_ROOT_PATH_MAX + 40];
    if (ue_table_path(path, sizeof path) != 0) return -1;
    snprintf(tmp, sizeof tmp, "%s.TMP", path);
    cJSON* root = cJSON_CreateObject();
    cJSON* words = cJSON_AddArrayToObject(root, "words");
    for (uint32_t i = 0; words && i < UE_TABLE_WORDS; i++)
        cJSON_AddItemToArray(words, cJSON_CreateNumber(table[i]));
    const int r = words ? mon_json_save_file(path, tmp, root) : 0;
    cJSON_Delete(root);
    return r == 1 ? 0 : -1;
}

/* T other than 0 and 1: the logical device number of a terminal (UEADM 065562B-065576B, read with
 * nd100-dis in the carved 003-S3CP):
 *   065562B  JPL I (010376B LOGPH): A the datafield of the logical device in T, 0 when there is none;
 *   065566B  no datafield: SAA 174, the error exit, 174B ILLEGAL PARAMETER into the saved A;
 *   065571B  JPL I (065631B): the terminal check; its error exit (065632B) is 311B THE SPECIFIED DEVICE
 *            IS NOT A TERMINAL (measured, below);
 *   065575B  X the datafield, word 12B of it into B-200B: the UE area of that terminal, which the
 *            functions then use instead of the caller's own.
 * Measured on lane 2 (SINTRAN III VSX/500 L, SYSTEM logged in on terminal 1, nobody on terminals 7 and
 * 44B; nd-lang probes MOZY and R21A, docs/measurements/moncall-321b-other-terminal-lane2-2026-12-13.md):
 *   function 1, T 7 and T 44B: the skip, A D T X unchanged, 30B words of 0;
 *   function 2, T 7: the skip; function 1 then gave the words written, the caller's own UEDAT unchanged;
 *   function 7, T 7 and T 44B, the first time after the start: the skip, three words 0, 3, 0;
 *   function 6, T 7: the skip, the same table as for T 1 (the table is in the segment, one for all);
 *   function 3, T 7, a word with bit 1 (006006B): 312B at P+1, as for T 1;
 *   T 2, 3, 400B: 311B at P+1, D T X unchanged; T 177777B: 174B at P+1.
 * A free terminal's UE area lives in its datafield record (MonDeviceRecord.ue_data).
 * Stopped by name, not measured: a terminal with a user logged in on it, the caller's own terminal
 * number other than 1, functions 3 and 4 with bit 1 clear, 5 and 8; and a
 * device that is neither a terminal nor on ndmonlib's tables of defined devices, since whether LOGPH
 * finds a datafield for it is not known here (lane 2 gave 311B for 400B and 174B for 177777B). */
static MonResult ue_other_device(MonContext* ctx, MonArgs_321B* a, uint32_t fn, uint32_t t) {
    char why[200];
    if (!is_terminal(t)) {
        if (mon_logical_device_defined(t) || mon_lane2_device_not_reserved(t)) {
            mon_set_error(ctx, 0311);   /* 311B THE SPECIFIED DEVICE IS NOT A TERMINAL, P+1 */
            return MON_ERROR;
        }
        snprintf(why, sizeof why, "UEAdministrator (321B) with T %oB, no terminal and no device known "
                                  "here: whether SINTRAN III has a datafield for it is not known", t);
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }
    MonSession* other = NULL;
    if (!mon_terminal_other_session(t, &other) && other != NULL && other->logged_in && fn == 7u &&
        !other->last_error.unknown && !other->last_error.break_unknown &&
        !other->last_error.user_break)
    {
        /* A user logged in on terminal T: that terminal's last error, taken. nd-lang probe M2PE on lane 2
         * (lane2-commands/M2PE.cmds, 2026-12-22), SYSTEM on terminal 47B: idle, 0 3 0 (as with nobody there);
         * after its program ended with ERROR 00 AT 5, 030060B 2 5, and then 0 3 0 again. Word 1 as for the own
         * terminal (mon_last_error_take). A break or an end not measured on that terminal stops below. */
        MonLastError *e = &other->last_error;
        uint8_t w[6] = {0u, 0u, 0u, 3u, 0u, 0u};
        if (e->code != 0u)
        {
            const uint16_t kind = (int16_t)(e->code & 0177400u) > 0 ? 2u : 3u;
            w[0] = (uint8_t)(e->code >> 8);
            w[1] = (uint8_t)e->code;
            w[2] = 0u;
            w[3] = (uint8_t)kind;
            w[4] = (uint8_t)(e->rerpr >> 8);
            w[5] = (uint8_t)e->rerpr;
            e->code = 0u;
            e->rerpr = 0u;
        }
        mon_area_put(&a->Data, w, sizeof w);
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    if (other != NULL || !mon_is_other_terminal(t))
    {
        snprintf(why, sizeof why,
                 "UEAdministrator (321B) with T %oB, the caller's own terminal or a "
                 "terminal with a user logged in (only function 7 with no break there is measured)",
                 t);
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }
    MonDeviceRecord* rec = mon_device_record(t);
    if (rec == NULL) {
        snprintf(why, sizeof why, "UEAdministrator (321B) with T %oB: no datafield record for the terminal", t);
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }
    uint8_t bytes[2u * UE_TABLE_WORDS];
    if (fn == 1u) {
        for (uint32_t i = 0; i < MON_UE_DATA_WORDS; i++) {
            bytes[2u * i] = (uint8_t)(rec->ue_data[i] >> 8);
            bytes[2u * i + 1u] = (uint8_t)rec->ue_data[i];
        }
        mon_area_put(&a->Data, bytes, 2u * MON_UE_DATA_WORDS);
    } else if (fn == 2u) {
        mon_area_get(&a->Data, bytes, 2u * MON_UE_DATA_WORDS);
        for (uint32_t i = 0; i < MON_UE_DATA_WORDS; i++) {
            rec->ue_data[i] = (uint16_t)(((uint16_t)bytes[2u * i] << 8) | bytes[2u * i + 1u]);
        }
    } else if (fn == 7u) {
        /* 0, 3, 0 the first time (MOZY 1, R21A 1 and 7), and the same again: nd-lang probe MPAD on lane 2
         * (docs/measurements/round22-lane2-2026-12-13.md section 3) gave the skip, A D T as loaded and 0, 3, 0
         * for T 7 twice and T 44B twice in one program, nobody logged in on either terminal. */
        static const uint8_t first[6] = {0u, 0u, 0u, 3u, 0u, 0u};
        mon_area_put(&a->Data, first, sizeof first);
        rec->ue_last_error_read = true;
    } else if (fn == 6u) {
        uint16_t table[UE_TABLE_WORDS];
        const char* bad = NULL;
        if (ue_table_load(table, &bad) != 0) {
            mon_request_halt(ctx, bad);
            return MON_ERROR;
        }
        for (uint32_t i = 0; i < UE_TABLE_WORDS; i++) {
            bytes[2u * i] = (uint8_t)(table[i] >> 8);
            bytes[2u * i + 1u] = (uint8_t)table[i];
        }
        mon_area_put(&a->Data, bytes, 2u * UE_TABLE_WORDS);
    } else if (fn == 3u || fn == 4u) {
        uint8_t w[2];
        mon_area_get(&a->Data, w, sizeof(w));
        uint16_t table[UE_TABLE_WORDS];
        const char* bad = NULL;
        if (ue_table_load(table, &bad) != 0) {
            mon_request_halt(ctx, bad);
            return MON_ERROR;
        }
        if ((w[1] & 2u) != 0u && table[0] == 023447u) {
            mon_set_error(ctx, 0312);   /* 312B NO TERMINATION HANDLING DEFINED, P+1 (R21A 4) */
            return MON_ERROR;
        }
        mon_request_halt(ctx, "UEAdministrator (321B) functions 3 and 4 on another terminal's flags: not measured");
        return MON_ERROR;
    } else {
        snprintf(why, sizeof why, "UEAdministrator (321B) function %u with T %oB (another terminal): not measured",
                 fn, t);
        mon_request_halt(ctx, why);
        return MON_ERROR;
    }
    mon_set_success(ctx);
    return MON_SUCCESS;
}

MonResult mon_work_321B_UEAdministrator(MonContext* ctx, MonArgs_321B* a) {
    const uint32_t fn = a->Function & 0177777u;
    if (fn < 1u || fn > 8u) {
        mon_set_error(ctx, 0201);   /* 201B ILLEGAL FUNCTION CODE into A, the return at P+1 */
        return MON_ERROR;
    }
    if ((a->User & 0177777u) > 1u) {
        return ue_other_device(ctx, a, fn, a->User & 0177777u);
    }
    uint16_t words[MON_UE_DATA_WORDS];
    uint8_t bytes[2u * UE_TABLE_WORDS];   /* the larger of UEDAT (30B words) and the UE table (37B) */
    if (fn == 1u) {
        mon_ue_data_get(words);
        for (uint32_t i = 0; i < MON_UE_DATA_WORDS; i++) {
            bytes[2u * i] = (uint8_t)(words[i] >> 8);
            bytes[2u * i + 1u] = (uint8_t)words[i];
        }
        mon_area_put(&a->Data, bytes, 2u * MON_UE_DATA_WORDS);
    } else if (fn == 2u) {
        mon_area_get(&a->Data, bytes, 2u * MON_UE_DATA_WORDS);
        for (uint32_t i = 0; i < MON_UE_DATA_WORDS; i++) {
            words[i] = (uint16_t)(((uint16_t)bytes[2u * i] << 8) | bytes[2u * i + 1u]);
        }
        mon_ue_data_put(words);
    } else if (fn == 7u) {
        /* The terminal's last error (mon_last_error_take in mon_terminal_state.c): 2 or 3 words
         * at X, nothing after them, and the error is cleared; A D T X unchanged, the skip, T 0
         * and T 1 the same (probe MONTA). PLANC-100-A-I01 asks it once when it starts. */
        uint16_t last[3];
        const uint32_t n = mon_last_error_take(last);
        if (n == 0u) {
            mon_request_halt(ctx, "UEAdministrator (321B) function 7 after a program that ended "
                                  "neither by 0B, 65B nor a user break: not measured"); /* BUGS.md M42 */
            return MON_ERROR;
        }
        for (uint32_t i = 0; i < n; i++) {
            bytes[2u * i] = (uint8_t)(last[i] >> 8);
            bytes[2u * i + 1u] = (uint8_t)last[i];
        }
        mon_area_put(&a->Data, bytes, 2u * n);
    } else if (fn == 3u || fn == 4u) {
        /* GET1L of the word at X, and 17B (065643B-065646B); the word is not written. */
        uint8_t w[2];
        mon_area_get(&a->Data, w, sizeof(w));
        const uint16_t bits = (uint16_t)((((uint16_t)w[0] << 8) | w[1]) & 017u);
        uint16_t table[UE_TABLE_WORDS];
        const char* why = NULL;
        if (ue_table_load(table, &why) != 0) {
            mon_request_halt(ctx, why);
            return MON_ERROR;
        }
        if ((bits & 2u) != 0u && table[0] == 023447u) {
            mon_set_error(ctx, 0312);   /* 312B NO TERMINATION HANDLING DEFINED, P+1 (MONKB 11-13) */
            return MON_ERROR;
        }
        if (fn == 3u) {
            mon_session()->ue_flags |= bits;
        } else {
            mon_session()->ue_flags &= (uint16_t)~bits;
        }
    } else if (fn == 6u) {
        uint16_t table[UE_TABLE_WORDS];
        const char* why = NULL;
        if (ue_table_load(table, &why) != 0) {
            mon_request_halt(ctx, why);
            return MON_ERROR;
        }
        for (uint32_t i = 0; i < UE_TABLE_WORDS; i++) {
            bytes[2u * i] = (uint8_t)(table[i] >> 8);
            bytes[2u * i + 1u] = (uint8_t)table[i];
        }
        mon_area_put(&a->Data, bytes, 2u * UE_TABLE_WORDS);
    } else if (fn == 5u) {
        /* 37B words from the saved X into the table (066413B-066435B), then MON 164B saves the segment:
         * the skip, A D T X unchanged (MONKA case 5, DEFF case 2). */
        uint16_t table[UE_TABLE_WORDS];
        const char* why = NULL;
        int same = 1;
        if (ue_table_load(table, &why) != 0) {
            mon_request_halt(ctx, why);
            return MON_ERROR;
        }
        mon_area_get(&a->Data, bytes, 2u * UE_TABLE_WORDS);
        for (uint32_t i = 0; i < UE_TABLE_WORDS; i++) {
            const uint16_t w = (uint16_t)(((uint16_t)bytes[2u * i] << 8) | bytes[2u * i + 1u]);
            if (w != table[i]) same = 0;
            table[i] = w;
        }
        if (!same && ue_table_save(table) != 0) {
            mon_request_halt(ctx, "UEAdministrator (321B) function 5: the UE table could not be written to "
                                  "UE-TABLE.JSON in the SINTRAN root (no root, or the write failed)");
            return MON_ERROR;
        }
    } else {
        /* Function 8: lane 2 gave 174B at P+1 from a program of a user logged in plainly (MONKA
         * case 8). The worker gives 174B unless a word of the area it saves is 2 (066600B); which
         * state that is was not read, so the call stops by name. */
        mon_request_halt(ctx, "UEAdministrator (321B) function 8 in the case where SINTRAN III "
                              "does not refuse it (174B) is not built");
        return MON_ERROR;
    }
    mon_set_success(ctx);
    return MON_SUCCESS;
}
