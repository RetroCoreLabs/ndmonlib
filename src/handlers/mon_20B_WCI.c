/*
 * MON 20B (16 decimal) WCI - the manual (ND-860228.2 EN, section 2.14) gives only the short name.
 * The worker: MCTAB[20B] = 103463B, segment 006-S3FS of SINTRAN III VSX/500 L (read at 005640B
 * of 044-S3IDPIT).
 *
 * It writes one byte, the low byte of A, into the buffer described by the five-word block at X
 * that 15B SETUP made (see mon_15B_SETUP.c and mon_25B_SetPosition.c for the words), at the byte
 * after the current one, and makes that byte the current one.
 *
 * The worker, read with nd100-dis at base 026000B:
 *   103463B-103474B  STD I to the save area, SPUSH, the five words copied in (031067B, T 5)
 *   103476B-103504B  word 2 (current) against word 3 (last): below it -> 103505B; else 103541B
 *   103505B-103513B  word 4 bit 2 flipped; when it is then 0, word 2 := word 2 + 1
 *   103514B-103540B  the buffer word at word 2 read in (031067B, T 1), the byte put into its
 *                    left half (bit 2 clear) or right half (bit 2 set), written back
 *   103541B-103550B  word 2 not below word 3: the write is done when bit 2 is 0 and bit 3 is 1
 *                    (the right-hand byte of the last word is still free); otherwise 44B (TOO
 *                    LONG PARAMETER) into A and the return at P+1
 *   103553B-103567B  the five words and the buffer word copied back (SUCPB 031064B); MIN ,B 4:
 *                    the skip return.
 * Measured on lane 2 (nd-lang probes MONQN, MONQP): buffers of 4, 5 and 6 bytes filled byte by
 * byte, also after a 25B to byte 1; every write skipped with A D T X kept, the byte in the half
 * the rule above gives, and the write after the last byte gave 44B at P+1 with nothing written.
 * Word 2 past word 3 (after a 25B past the end) was not measured and stops by name.
 */

#include "mon.h"
#include "mon_calling_gen.h"

MonResult mon_work_20B_WCI(MonContext* ctx, MonArgs_20B* a) {
    uint8_t blk[10];
    mon_area_get(&a->Block, blk, sizeof(blk));
    uint16_t w[5];
    for (uint32_t i = 0; i < 5u; i++) {
        w[i] = (uint16_t)(((uint16_t)blk[2u * i] << 8) | blk[2u * i + 1u]);
    }
    if (w[2] > w[3]) {
        mon_request_halt(ctx, "WCI (20B) with the current byte past the last word was not "
                              "measured on SINTRAN III");
        return MON_ERROR;
    }
    if (w[2] == w[3] && !((w[4] & 04u) == 0u && (w[4] & 010u) != 0u)) {
        mon_set_error(ctx, 044);                  /* 44B TOO LONG PARAMETER into A, P+1 */
        return MON_ERROR;
    }
    w[4] = (uint16_t)(w[4] ^ 04u);                /* 103506B BSET BCM 20 DT */
    if ((w[4] & 04u) == 0u) {
        w[2] = (uint16_t)(w[2] + 1u);             /* 103511B RADD AD1 0 DA */
    }
    /* The buffer word at word 2, through the same memory as the block. */
    const MonArea at = {a->Block.ctx, a->Block.c, w[2]};
    uint8_t bw[2];
    mon_area_get(&at, bw, 2u);
    if ((w[4] & 04u) != 0u) {
        bw[1] = (uint8_t)a->Byte;                 /* the right-hand byte */
    } else {
        bw[0] = (uint8_t)a->Byte;                 /* the left-hand byte */
    }
    mon_area_put(&at, bw, 2u);
    for (uint32_t i = 0; i < 5u; i++) {
        blk[2u * i] = (uint8_t)(w[i] >> 8);
        blk[2u * i + 1u] = (uint8_t)w[i];
    }
    mon_area_put(&a->Block, blk, sizeof(blk));
    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* The ND-500 entry: 20B from an ND-500 program was not measured. */
MonResult mon_20B_WCI(MonContext* ctx) {
    mon_request_halt(ctx, "WCI (20B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}
