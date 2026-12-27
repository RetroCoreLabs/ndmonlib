/*
 * MON 511B [DVIO/DeviceInputOutput]
 *
 * The FUSED terminal output+input call: it writes a prompt to a device and then
 * reads a line back from it. The carve names its input phase XNINSTR, which is
 * literally MON 503B DVINST's body - so 511B == 504B DVOUTS followed by
 * 503B DVINST on the same device. This handler therefore DELEGATES to the
 * shared DVOUTS/DVINST cores (mon_device_io.h) rather than duplicating them.
 *
 * =========================================================================
 * ARGUMENT MAPPING - ESTABLISHED FROM EVIDENCE (2026-07-16), NOT GUESSED
 * =========================================================================
 *
 * The ND LINKER (the ND Linker disassembly linker-b01.dom.asm (kept outside the repositories)) has exactly ONE
 * call site for each of 503B/504B/511B, and each is a bare pass-through thunk:
 *
 *   B004AC8A: ents $0x4C
 *   B004AC90: call $0xF8000143,$0xE ,b.0x14,b.0x18,b.0x1C,@b.0x20,b.0x24..b.0x48   ; 503B
 *   B004ACA7: ents $0x20
 *   B004ACAD: call $0xF8000144,$0x3 ,b.0x14,b.0x18,@b.0x1C                         ; 504B
 *   B004ACB9: ents $0x54
 *   B004ACBF: call $0xF8000149,$0x10,b.0x14,b.0x18,@b.0x1C,@b.0x20,b.0x24..b.0x50  ; 511B
 *
 * Nothing runs between `ents` and the `call`, so the thunk's b.0x14.. slots ARE
 * its incoming arguments. Each thunk has ONE caller, which calls it with ZERO
 * CALLG args (`call $0xB004ACB9,$0x0`) after building the block at the top of
 * its own frame (b.0x164..b.0x1A0, i.e. a fixed +0x150 from the thunk's view):
 *
 *   511B caller @ B00474A1..B0047535        503B caller @ B004754F..B00475C0
 *     b.0x164 <- b.0x58        arg0           b.0x164 <- b.0x58        arg0
 *     b.0x168 <- b.0xFC        arg1           b.0x168 <- b.0xF0        arg1
 *     b.0x16C <- laddr @b.0x114+  arg2        b.0x16C  (READ AFTER)    arg2 OUT
 *     b.0x170 <- laddr @b.0xD8+   arg3        b.0x170 <- laddr @b.0xD8+   arg3
 *     b.0x174 <- b.0x100       arg4           b.0x174 <- b.0x100       arg4
 *     b.0x178 <- b.0xF8        arg5           b.0x178 <- b.0xF8        arg5
 *     b.0x17C <- b.0x104       arg6           b.0x17C <- b.0x104       arg6
 *     b.0x180 <- b.0x108       arg7           b.0x180 <- b.0x108       arg7
 *     b.0x184 <- b.0x10C       arg8           b.0x184 <- b.0x10C       arg8
 *     b.0x188 <- b.0x110       arg9           b.0x188 <- b.0x110       arg9
 *     b.0x18C..0x198 <- T[0..3] arg10..13     b.0x18C..0x198 <- T[0..3] arg10..13
 *     b.0x19C <- b.0xF0        arg14          -
 *     b.0x1A0  (READ AFTER)    arg15 OUT      -
 *
 * Three independent confirmations that this mapping is real:
 *   1. 511B args 0..2 are built by an instruction sequence BYTE-IDENTICAL to the
 *      504B DVOUTS caller's (same `w move $0xB0053068,b.0x114` / `by2 laddr
 *      @b.0x114+` / `w2 =: b.0x16C`), and all three callers take arg0 from the
 *      same b.0x58. So args 0..2 ARE DVOUTS' (DeviceNo, NoOfBytes, @Buffer).
 *   2. arg4 is written `w move $0x7,b.0x100` at B004745C; the live probe observed
 *      arg[4] == 7.
 *   3. args 10..13 are read from the table at 0xB0052F04, whose bytes in the
 *      loaded image are FF FF FF FF | 00 00 00 00 | 00 00 00 00 | 00 00 00 03;
 *      the live probe observed arg[10..13] == -1, 0, 0, 3.
 *
 * The arithmetic 3 + (14 - 1 shared DeviceNo) = 16 predicted the COUNT but not
 * the ORDER: DVINST's MaxNo and returned-count are relocated to the END (14, 15)
 * so that indices 1..2 can carry the output phase. A mapping built on that
 * arithmetic would have put MaxNo at arg1 and clobbered the output byte count.
 * This is why it was not guessed.
 *
 *   arg[ 0]  DeviceNo            (1 = own terminal)          } output phase
 *   arg[ 1]  NoOfBytes to write                              } == 504B DVOUTS
 *   arg[ 2]  @output buffer (the prompt)                     }
 *   arg[ 3]  @input buffer                                   } input phase
 *   arg[ 4]  BreakStrat          (observed 7)                } == 503B DVINST
 *   arg[ 5]  EchoStrat           (observed -1)               }    args 3..13,
 *   arg[ 6..9]   break/echo table words or string field      }    same indices
 *   arg[10..13]  table words from 0xB0052F04 {-1,0,0,3}      }
 *   arg[14]  MaxNo to read       (observed 12)
 *   arg[15]  @returned byte count   *** OUT PARAMETER ***
 *
 * arg[15] is written by NOBODY before the call and read immediately after it
 * (`B0047539: w move b.0x1A0,b.0xA8`) - exactly the shape of the MON 412B FSCNT
 * bug. It MUST be written or the caller keeps a stale count.
 *
 * STILL UNPROVEN (do not state as fact): the precise semantics of args 6..9.
 * The caller fills b.0x104.. via an `h smove` from a [len][ptr] descriptor at
 * 0xB0052854 / 0xB005285C, so they are NOT plainly a 128-bit break table in the
 * linker's usage. This handler does not need to resolve that: it passes indices
 * 4..13 through to the SAME DVINST core, which is what the linker's own DVINST
 * call site does with the identical values from the identical frame slots.
 *
 * NOTE: this handler must NOT be registered MON_STATUS_NOT_IMPLEMENTED - the
 * dispatcher (mon_dispatch.c:173) short-circuits that status and never calls the
 * handler at all.
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN); carve
 * .../L-VSX-500/re/mon-analysis/511B-DVIO/ (NB: the carve documents 511B at the
 * level-12 driver / ND-500 message-buffer level, NOT the CALLG arg-list model
 * used here - take the arg shape from the call sites above, semantics from the
 * carve).
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_device_io.h"
#include "mon_file_table.h"
#include "mon_session.h"
#include <stdlib.h>

/* Argument indices - see the mapping table above. */
#define DVIO_ARG_DEVICE      0
#define DVIO_ARG_OUT_COUNT   1
#define DVIO_ARG_OUT_BUFFER  2
#define DVIO_ARG_IN_BUFFER   3
#define DVIO_ARG_MAX_BYTES  14
#define DVIO_ARG_RET_COUNT  15

#define DVIO_MIN_ARGS       16

MonResult mon_511B_DVIO(MonContext* ctx) {
    if (ctx->arg_count < DVIO_MIN_ARGS) {
        mon_log(MON_LOG_WARN, MON_ID_511B ": Missing parameters (need %u, got %u)",
                DVIO_MIN_ARGS, ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }

    if (getenv("ND500X_DVIO_DUMP")) {
        for (uint32_t i = 0; i < ctx->arg_count && i < 20; i++) {
            uint32_t ea = ctx->arg_addresses[i];
            uint32_t v  = mon_read_param_word(ctx, (int)i);
            mon_log(MON_LOG_WARN, "   arg[%u] ea=0x%08X value=0x%08X (%u)", i, ea, v, v);
        }
    }

    uint32_t device_no   = mon_file_terminal_device(mon_read_param_word(ctx, DVIO_ARG_DEVICE));
    uint32_t out_bytes   = mon_read_param_word(ctx, DVIO_ARG_OUT_COUNT);
    uint32_t out_buffer  = ctx->arg_addresses[DVIO_ARG_OUT_BUFFER];
    uint32_t max_bytes   = mon_read_param_word(ctx, DVIO_ARG_MAX_BYTES);
    uint32_t in_buffer   = ctx->arg_addresses[DVIO_ARG_IN_BUFFER];

    mon_log(MON_LOG_DEBUG, MON_ID_511B
            ": IN: DeviceNo=%u (%o), OutBytes=%u, OutBuf=0x%08X, MaxNo=%u, InBuf=0x%08X",
            device_no, device_no, out_bytes, out_buffer, max_bytes, in_buffer);

    /* Another terminal, a number with no device and a file number: 1013B "Illegal monitor call number" in W1, nothing
     * printed, the count and the buffer as they were (11B, 777B, 44B, 47B, 1040B, 100B at the console and at 47B; nd-lang
     * probe GTNV, a direct call, which does not see the K flag: that it is the error return is read from W1; the other
     * file numbers: inference). The own number is the own terminal. */
    if (mon_is_other_terminal(device_no) && mon_device_holder(device_no, IO_FLAG_OUTPUT) == mon_session()) {
        /* Measured (nd-lang probes GTOT, GTOV, lane 2): the text came out there, the program waited
         * for input from that terminal; XY CR typed there was echoed XY and came back as 3 bytes
         * as typed (D8 59 8D), the rest of the buffer as it was, W1 0. A second 511B after 123B had
         * released the input part wrote nothing and never returned. ndmonlib has no way to read a
         * byte typed at another terminal (no host hook), so this stops by name (BUGS.md M55). */
        mon_request_halt(ctx, "DVIO (511B) of another terminal whose output part is reserved: reading "
                              "the input of another terminal is not built");
        return MON_ERROR;
    }
    /* An open file's number: not measured (GTNV asked 100B, with no file open with it); BUGS.md M55 had "511B of the file
     * numbers not asked" as inference, so it stops by name (2026-12-27). */
    if (is_mass_storage_file(device_no)) {
        const OpenFileEntry* e = mon_file_table_get((int)device_no);
        if (e && e->in_use) {
            mon_request_halt(ctx, "DVIO (511B) of an open file's number: not measured on SINTRAN III");
            return MON_ERROR;
        }
    }
    if (mon_is_other_terminal(device_no) || (device_no != 0u && mon_is_no_device(device_no)) ||
        is_mass_storage_file(device_no)) {
        mon_set_error(ctx, MON_ERR_ND500_ILLEGAL_MON_CALL);   /* 1013B */
        return MON_ERROR;
    }

    /* ---- Output phase: write the prompt (504B DVOUTS core) ---------------- */
    /* Not again when this is the same call coming back after it waited: with nothing typed yet,
     * or with part of its line typed (a host that waits outside the call,
     * MonSession.reads_wait_outside). Real SINTRAN writes the prompt once (lane 2 boot 316,
     * BUGS.md M242). */
    const bool part_line = mon_session()->part_line_on &&
                           mon_session()->part_line_at == ctx->instruction_address;
    MonResult r = part_line ? MON_SUCCESS
                            : mon_dvouts_write(ctx, device_no, out_bytes, out_buffer);
    if (r != MON_SUCCESS) {
        mon_log(MON_LOG_WARN, MON_ID_511B ": output phase failed");
        return r;  /* error already set on ctx by the core */
    }

    /* ---- Input phase: read the reply (503B DVINST core) ------------------- *
     * Strategy/table arguments live at indices 4..13 for BOTH calls, so the
     * core reads them from ctx directly. Only DevNo/MaxNo/retcount/buffer move.
     *
     * If the device has no input the core requests a wait: the MON is left
     * UNCOMMITTED, the CPU rewinds to the CALLG and re-dispatches on resume.
     * The prompt is NOT written again on that retry (503B marks the call in
     * MonSession.part_line_at). Measured, lane 2 boot 316 (session.log bytes
     * 1900-2700, LINKER-B01 at terminal type 93): at "NDL(ADV): " the field
     * clear ESC[6;11H ESC[0m, 69 spaces, ESC[0m ESC[6;11H ESC[0m comes out ONCE,
     * then the echo of the line typed after it; the same at line 7. BUGS.md M242. */
    r = mon_dvinst_read(ctx, device_no, max_bytes, DVIO_ARG_RET_COUNT, in_buffer);
    if (r != MON_SUCCESS) {
        mon_log(MON_LOG_WARN, MON_ID_511B ": input phase failed");
        return r;  /* error already set on ctx by the core */
    }
    if (ctx->wait_requested) {
        /* Not committed - do not set success; the CALLG will retry. */
        mon_log(MON_LOG_DEBUG, MON_ID_511B ": no input on device %u - suspend and retry",
                device_no);
        return MON_SUCCESS;
    }

    mon_set_success(ctx);
    return MON_SUCCESS;
}
