/*
 * MON 42B (34 decimal) - not in the Monitor Calls manual (ND-860228.2 EN); called OpenFromBuffer
 * here after what it does. MCTAB[42B] = 103037B in segment 006-S3FS of SINTRAN III VSX/500 L
 * (read at 005662B of 044-S3IDPIT). That is one of four entries into the open-file code:
 * 220B DirectOpen at 103026B, 235B at 103031B, 50B OpenFile at 103034B, 42B at 103037B; each
 * sets the M and K flags its own way and joins the same body at 103041B.
 *
 * 42B opens a file as 50B does (A the default type, T the access code; the number in A on the
 * skip return, an error code in A at P+1), but the name is in the buffer that 15B SETUP and 20B
 * WCI fill: X is the five-word block, and the name is the bytes from the first up to the current
 * one. The worker, read with nd100-dis at base 026000B: X 0 goes the 50B way (103073B JXZ);
 * otherwise the five words are copied in (031067B, T 5), the byte count is (word 2 - word 0) * 2,
 * less one when word 4 bit 2 is clear (103106B-103115B), the bytes are copied from word 0 + 1
 * and an apostrophe put after them (103133B SAA 47), and the body opens the file.
 * Measured on lane 2 (nd-lang probe MONQQ, 15B with A:D 30B and the name written byte by byte
 * with 20B, type 'DATA', D T X kept every time):
 *   "QQN1" access 0: the skip, A 101B (a new file);  QQN1 access 1: the skip, 101B;
 *   QQNOSUCH: P+1, 56B;  QQN1XY then 25B with D 4: the skip, 101B (QQN1 opened: the name ends at
 *   the current byte);  QQN1:DATA: the skip, 101B.
 * The open itself is mon_work_50B_OpenFile (the same SINTRAN body). X 0 and a name longer than
 * 50B's 64 bytes, and an empty name, were not measured and stop by name.
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include <string.h>

MonResult mon_work_42B_OpenFromBuffer(MonContext* ctx, MonArgs_42B* a) {
    if (a->Block.addr == 0u) {
        mon_request_halt(ctx, "OpenFromBuffer (42B) with X = 0 was not measured on SINTRAN III");
        return MON_ERROR;
    }
    uint8_t blk[10];
    mon_area_get(&a->Block, blk, sizeof(blk));
    const uint16_t w0 = (uint16_t)(((uint16_t)blk[0] << 8) | blk[1]);
    const uint16_t w2 = (uint16_t)(((uint16_t)blk[4] << 8) | blk[5]);
    const uint16_t w4 = (uint16_t)(((uint16_t)blk[8] << 8) | blk[9]);
    int32_t n = (int32_t)(int16_t)(uint16_t)(w2 - w0) * 2;     /* 103106B-103110B */
    if ((w4 & 04u) == 0u) {
        n -= 1;                                                 /* 103113B-103115B */
    }
    MonArgs_50B o;
    memset(&o, 0, sizeof o);
    if (n <= 0 || (uint32_t)n > sizeof(o.FileName)) {
        mon_request_halt(ctx, "OpenFromBuffer (42B) with an empty name or one above 64 bytes was "
                              "not measured on SINTRAN III");
        return MON_ERROR;
    }
    {
        uint8_t words[sizeof(o.FileName) + 2u];
        const MonArea from = {a->Block.ctx, a->Block.c, (uint32_t)(uint16_t)(w0 + 1u)};
        mon_area_get(&from, words, ((uint32_t)n + 1u) & ~1u);
        memcpy(o.FileName, words, (size_t)n);
    }
    o.FileName_len = (uint32_t)n;
    memcpy(o.FileType, a->FileType, sizeof(o.FileType));
    o.FileType_len = a->FileType_len;
    o.AccessCode = a->AccessCode;
    const MonResult r = mon_work_50B_OpenFile(ctx, &o);
    a->FileNo = o.FileNo;
    return r;
}

/* The ND-500 entry: 42B from an ND-500 program was not measured. */
MonResult mon_42B_OpenFromBuffer(MonContext* ctx) {
    mon_request_halt(ctx, "OpenFromBuffer (42B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}
