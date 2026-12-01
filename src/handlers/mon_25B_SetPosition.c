/*
 * MON 25B (21 decimal) - not in the Monitor Calls manual (ND-860228.2 EN), and not in its table
 * of short names. Called here SetPosition after what it does; the worker has no exported name
 * (MCTAB[25B] = 103602B, segment 006-S3FS of SINTRAN III VSX/500 L, read at 005645B of
 * 044-S3IDPIT).
 *
 * It works on the five-word block that 15B SETUP writes at X (mon_15B_SETUP.c): word 0 = the
 * buffer's word address - 1, word 1 = the same at SETUP, word 2 = the word of the current byte,
 * word 3 = the word of the last byte, word 4 = flags (bit 2 set: the current byte is the
 * right-hand byte of word 2; bit 3 set: the last byte is the right-hand byte of word 3).
 * 25B sets the current byte to byte D of the buffer (counting the first byte as 1; 0 is the
 * position before the first byte, where SETUP leaves it).
 *
 * The worker, read with nd100-dis at base 026000B:
 *   103602B-103613B  STD I to the save area, SPUSH, and the five words copied in from the
 *                    user's X (031067B, T 5)
 *   103615B-103616B  a word of the saved registers below 0 is taken as 0 (JAN -> 103663B
 *                    clears A and D)
 *   103617B-103634B  SHD SHR 1; word 2 := word 0 plus the half, plus one when the bit shifted
 *                    out was 1; word 4 bit 2 from that bit
 *   103636B-103662B  a comparison of word 2 with word 1, which can put word 1 into word 2; not
 *                    reached in any measured case, because word 1 equals word 0 after SETUP and
 *                    no call measured changes it
 *   103673B-103702B  the five words copied back to the user (SUCPB 031064B, T 5); P+1.
 * Measured on lane 2 (nd-lang probe MONQO, twelve cases after a fresh 15B each, and MONQN):
 * back at P+1 with A D T X as loaded; D 0, 1, 2, 5, 11B, 12B, 13B give word 2 = word 0 +
 * (D + 1) / 2 and bit 2 = D even, also past word 3 (no error); D 177777B gives the same as 0;
 * A 1 and A 177777B with D 0 give the same as A 0. Only words 2 and 4 change.
 */

#include "mon.h"
#include "mon_calling_gen.h"

MonResult mon_work_25B_SetPosition(MonContext* ctx, MonArgs_25B* a) {
    uint16_t w[5];
    for (uint32_t i = 0; i < 5u; i++) {
        w[i] = (uint16_t)(((uint16_t)a->Block[2u * i] << 8) | a->Block[2u * i + 1u]);
    }
    if (w[1] != w[0]) {
        /* The worker's comparison with word 1 (103636B-103662B) was not measured. */
        mon_request_halt(ctx, "SetPosition (25B) on a block whose word 1 differs from word 0 "
                              "was not measured on SINTRAN III");
        return MON_ERROR;
    }
    uint16_t d = (uint16_t)a->Position;
    if ((d & 0100000u) != 0u) {
        d = 0u;                                   /* 103616B JAN: below 0 is taken as 0 */
    }
    w[2] = (uint16_t)(w[0] + ((d + 1u) >> 1));
    if ((d & 1u) == 0u) {
        w[4] = (uint16_t)(w[4] | 04u);            /* even: the right-hand byte */
    } else {
        w[4] = (uint16_t)(w[4] & ~04u);
    }
    for (uint32_t i = 0; i < 5u; i++) {
        a->Block[2u * i] = (uint8_t)(w[i] >> 8);
        a->Block[2u * i + 1u] = (uint8_t)w[i];
    }
    a->Block_len = sizeof(a->Block);
    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* The ND-500 entry: 25B from an ND-500 program was not measured. */
MonResult mon_25B_SetPosition(MonContext* ctx) {
    mon_request_halt(ctx, "SetPosition (25B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}
