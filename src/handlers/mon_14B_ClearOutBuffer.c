/*
 * MON 14B (12 decimal): ClearOutBuffer (COBUF)
 *
 * Clears a device output buffer. Output to character devices, e.g. terminals, are temporarily
 * stored in this buffer (ND-860228.2 EN). Parameter: [I] DeviceNumber (T on the ND-100).
 *
 * Measured (nd-lang docs/measurements/connect-to-sintranx-lane2-2026-12-08.md section 2): the real
 * COSMOS CONNECT-TO (COS-CONN-TO-E02) calls it at P=135066B with T 1 before it prints
 * "-- CONNECTION TIMEOUT --"; SINTRAN III VSX/500 L on nd100x (lane 2) gives the skip return with
 * A 1, D 27B, T 1, X 4153B, the registers as loaded.
 *
 * Not measured, so stopped by name (ndmonlib BUGS M88):
 *   - any T but 1;
 *   - T 1 on a TAD (mon_session()->link set): the TAD driver (mon_tad_driver.c) holds the text
 *     written so far in a letter until 7RFI or the log-out's flush; whether COBUF drops that text,
 *     sends it, or leaves it is not known;
 *   - the ND-500 entry.
 * On a plain console ndmonlib hands every byte to write_char as it is written and holds none, so
 * there is nothing of ours to clear. Whether SINTRAN III drops bytes still waiting in its own ring
 * buffer was not seen in the trace (the carve, NDInsight mon-analysis 014B-ClearOutBuffer, puts COBUF
 * in one body with CIBUF but the MON 14 -> COBUF link crosses an uncarved bridge).
 */

#include "mon.h"
#include "mon_calling_gen.h"
#include "mon_session.h"

/* The ND-100 work part (the generated entry mon_nd100_14B: T the device number; the skip return). */
MonResult mon_work_14B_ClearOutBuffer(MonContext* ctx, MonArgs_14B* a) {
    if (a->DeviceNumber != 1u) {
        mon_request_halt(ctx, "ClearOutBuffer (14B) for a device number other than 1 was not measured on SINTRAN III");
        return MON_ERROR;
    }
    if (mon_session()->link != NULL) {
        mon_request_halt(ctx, "ClearOutBuffer (14B) on a TAD: what happens to the text the TAD driver holds is not measured");
        return MON_ERROR;
    }
    mon_set_success(ctx);
    return MON_SUCCESS;
}

/* The ND-500 entry: 14B from an ND-500 program was not measured. */
MonResult mon_14B_ClearOutBuffer(MonContext* ctx) {
    mon_request_halt(ctx, "ClearOutBuffer (14B) from an ND-500 program was not measured on SINTRAN III");
    return MON_ERROR;
}
