/*
 * MON 15B (13 decimal): SETUP - not in the Monitor Calls manual (ND-860228.2 EN).
 *
 * The worker is SETUP = 103417B in segment 006-S3FS of SINTRAN III VSX/500 L (MCTAB[15B] at
 * 005635B in 044-S3IDPIT; name from L07 SYMBOL-1-LIST). Read with nd100-dis at base 026000B:
 *   103424B  SAD SHR 1        A:D (the byte count, a double word) shifted right one
 *   103425B  A := D, D := 0, A := A + T (T the buffer's word address)
 *   103430B  the bit shifted out sets D bit 3 when it was 0 (BSET BAC 30 DD), and with D bit 3
 *            set A := A - 1 (BSKP ZRO 30 DD skips RADD CM1 0 DA when it is clear)
 *   103434B  X := B + 6; STA ,X 3; T := T - 1; STT ,X 0, ,X 1, ,X 2; A := 7 + D; STA ,X 4
 *   103446B  SUCPB (031064B) with T 5: the five words go to the address in the user's X.
 * So, for a buffer of A:D bytes at word T: words 0, 1, 2 = T - 1; word 3 = T + ((A:D) - 1) >> 1
 * (the word of the last byte), word 4 = 7, plus 10B when the count is even (the last byte is the
 * right-hand byte of its word). What SINTRAN uses the five words for is not known.
 * Measured on lane 2 (nd-lang probes MONPE and MONQL, nine cases of A and D): back at P+1 with
 * A D T X as loaded, exactly these five words written.
 */

#include "mon.h"
#include "mon_calling_gen.h"

/* The ND-100 work part (the generated entry mon_nd100_15B: A:D the count, T the buffer, X the
 * five words; back at P+1). */
MonResult mon_work_15B_SETUP(MonContext* ctx, MonArgs_15B* a) {
    const uint32_t count = a->ByteCount;          /* A high, D low */
    const uint16_t t = (uint16_t)a->Buffer;
    uint16_t lo = (uint16_t)(count >> 1);         /* SAD SHR 1, the D word of it */
    uint16_t w4 = 7u;
    if ((count & 1u) == 0u) {                     /* the bit shifted out was 0 */
        w4 = (uint16_t)(w4 + 010u);
        lo = (uint16_t)(lo - 1u);
    }
    const uint16_t words[5] = {(uint16_t)(t - 1u), (uint16_t)(t - 1u), (uint16_t)(t - 1u),
                               (uint16_t)(t + lo), w4};
    for (uint32_t i = 0; i < 5u; i++) {
        a->Block[2u * i] = (uint8_t)(words[i] >> 8);
        a->Block[2u * i + 1u] = (uint8_t)words[i];
    }
    a->Block_len = sizeof(a->Block);
    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* The ND-500 entry: 15B from an ND-500 program was not measured. */
MonResult mon_15B_SETUP(MonContext* ctx) {
    mon_request_halt(ctx, "SETUP (15B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}
