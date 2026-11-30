/*
 * MON 67B [OSIZE/OutBufferSpace]
 *
 * Gets the number of free bytes in the output buffer (number of bytes
 * which can be written before the program must wait).
 *
 * Terminals and other character devices place output in a buffer.
 * Monitor calls like OutByte write to this buffer.
 *
 * Use ExecutionInfo to get the logical device number for terminals.
 * You can specify 1 for your own terminal.
 * This monitor call is not available for internal devices.
 *
 * Parameters:
 *   [I] DeviceNumber (INTEGER): Logical device number. Use 1 for your own terminal.
 *   [O] NoOfBytes (INTEGER): Number of free bytes in output buffer (returned in I1).
 *
 * Returns:
 *   K flag set on error, error code in I1
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN)
 */

#include "mon.h"
#include "mon_log.h"

/* Not implemented (registered MON_STATUS_NOT_IMPLEMENTED in mon_registry.c, so the
 * dispatcher stops the call by name and this body is not reached from it). This handler
 * answered 2048 free bytes for every terminal and 174B for a file number; SINTRAN III gave
 * 184 for the own terminal (nd-lang probe MC29) and the size of the buffer was not
 * measured, so there is no answer to give. The body says the same as the registry: an
 * error, no success path. */
MonResult mon_67B_OutBufferSpace(MonContext* ctx) {
    MON_LOG_IN_WORD(ctx, 0, "DeviceNumber");
    mon_log(MON_LOG_WARN, MON_ID_67B ": not implemented (the free space SINTRAN III gives was not measured)");
    mon_set_error(ctx, -1);
    return MON_ERROR;
}
