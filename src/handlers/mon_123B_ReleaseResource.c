/*
 * MON 123B [RELES/ReleaseResource]
 *
 * Releases a reserved device or file. The resource can then be used by
 * another program. You reserve a device or opened file with ReserveResource.
 * Some devices, e.g. terminals, have both an input and output part. You can
 * only release one part with each ReleaseResource call.
 *
 * - A normal termination of an RT program releases all resources.
 * - Reserve the device with ReserveResource or ForceReserve.
 * - CloseFile or @CLOSE-FILE releases reserved files.
 *
 * Parameters:
 *   [I] DeviceNumber (WORD): Logical device number
 *   [I] IOFlag (WORD): 0=input part, 1=output part
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN)
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_file_table.h"
#include "mon_calling_gen.h"

/* The ND-100 work part (the generated entry mon_nd100_123B: A the address of the list of the two
 * parameters' addresses, back at P+1, the answer in A). Measured from ND-100 RT programs on lane 2:
 * - nd-lang probe MONYK (run RTY3, rt-152b-124b-105b-lane2-2026-12-06.md, lines J and L): the
 *   release of a part the caller holds gives A 0 and frees it; the release of a part another
 *   program holds (a 124B had reserved it for the passive RT program REGSA) gives A 177777B and
 *   the part stays reserved (as probe MONLO saw for another terminal's part).
 * - nd-lang probe DEV1B (rt-loading-lane2-2026-12-05.md section 4): the release of a part the
 *   caller does not hold came back at P+1; what A held was not seen there. Run RTY5 (lane 2,
 *   2026-12-22, twice, tools/image/lane2-commands/RTY5.cmds, lines J and L): the release of a
 *   free part (nobody held it) gave A 0 at P+1. The carve's no-op is BRELE 010610B (see
 *   mon_release_device).
 * A bad device number or IOFlag was not measured from an ND-100 program: stopped by name. */
/* The part RELES works on. L07 carve of RELES (NDInsight mon-analysis/122B-ReserveResource/
 * RPIT-WORKER-AND-SERVER-ADM-2026-12-25.md, "Shared device lookup" step 3, read in the bytes): IOFlag 0 takes the
 * input part, any other value the output part. Measured on lane 2 boot 482: TPE-MON's 123B with IOFlag 7 and 1061B
 * on its own terminal gave A 0 at P+1. */
static uint8_t reles_part(uint32_t io_flag) {
    return io_flag == 0u ? (uint8_t)IO_FLAG_INPUT : (uint8_t)IO_FLAG_OUTPUT;
}

MonResult mon_work_123B_ReleaseResource(MonContext* ctx, MonArgs_123B* a) {
    const uint8_t part = reles_part(a->IOFlag);
    const int result = mon_release_device(a->DeviceNumber, part);
    if (result == 0) {
        a->Status = 0u;                       /* MONYK J */
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    if (result == -2) {
        a->Status = 0u;                       /* RTY5 J, L: a free part, A 0 */
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    if (result == -1 && mon_is_device_reserved(a->DeviceNumber, part)) {
        a->Status = 0177777u;                 /* MONYK L: another program holds it, it stays so */
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    mon_request_halt(ctx, "ReleaseResource (123B) from an ND-100 program: a bad device number or IOFlag "
                          "was not measured");
    return MON_ERROR;
}

MonResult mon_123B_ReleaseResource(MonContext* ctx) {
    /* Defensive check for argument count */
    if (ctx->arg_count < 2) {
        mon_log(MON_LOG_WARN, MON_ID_123B ": Missing parameters (need 2, got %u)",
                ctx->arg_count);
        mon_set_error(ctx, MON_ERR_MISSING_PARAMETER);  /* 157B Missing parameter */
        return MON_ERROR;
    }

    /* Read input parameters */
    uint32_t device_no = (uint32_t)mon_file_number_nd500((int)mon_read_param_word(ctx, 0)); /* the program's number to the slot, once (docs/FILE-NUMBER-SPACES.md) */
    const uint32_t io_flag = reles_part(mon_read_param_word(ctx, 1));

    MON_LOG_IN_WORD(ctx, 0, "DeviceNumber");
    MON_LOG_IN_WORD(ctx, 1, "IOFlag");

    mon_log(MON_LOG_DEBUG, MON_ID_123B ": IN: DeviceNo=%o, IOFlag=%o",
            device_no, io_flag);

    /* Call release API. Return codes: 0 = released, -2 = valid device but not
     * reserved, or a terminal with a user (GTNR), -1 = invalid device number, -52 = invalid io_flag. */
    int result = mon_release_device(device_no, (uint8_t)io_flag);

    if (result == -2) {
        /* Carved L07 RELES: releasing an unreserved (but valid) resource is an
         * idempotent SUCCESS no-op - error 005B belongs to the I/O operations
         * that REQUIRE a reservation, never to RELES itself. */
        mon_log(MON_LOG_DEBUG, MON_ID_123B ": Device %o (%s) not reserved - success no-op",
                device_no, io_flag == 0 ? "input" : "output");
        mon_set_success(ctx);
        return MON_SUCCESS;
    }
    if (result == -1 && mon_is_device_reserved(device_no, (uint8_t)io_flag)) {
        /* Another terminal has it. An ND-100 program got 177777B and it stayed reserved (probe
         * MONLO); what an ND-500 program gets was not measured. */
        mon_request_halt(ctx, "ReleaseResource (123B): the release of a device another terminal has "
                              "reserved was not measured from an ND-500 program");
        return MON_ERROR;
    }
    if (result < 0) {
        /* Genuinely bad parameter (invalid device number or io_flag). */
        mon_log(MON_LOG_INFO, MON_ID_123B ": Device %o (%s) release rejected (bad parameter)",
                device_no, io_flag == 0 ? "input" : "output");
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);  /* 174B Illegal parameter */
        return MON_ERROR;
    }

    mon_log(MON_LOG_INFO, MON_ID_123B ": OUT: Device %o (%s) released",
            device_no, io_flag == 0 ? "input" : "output");

    mon_set_success(ctx);
    return MON_SUCCESS;
}
