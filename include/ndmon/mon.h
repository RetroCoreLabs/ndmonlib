/*
 * libmon - SINTRAN III Monitor Call Emulation Library
 *
 * Public API for MON call handling in ND-500 emulators.
 *
 * Usage:
 *   1. Call mon_init() at startup
 *   2. Set up memory access callbacks in MonContext
 *   3. Call mon_dispatch() when CALL/CALLG targets segment 31
 *   4. Check ctx->halt_requested and ctx->break_requested after dispatch
 *
 * Reference: ND-860228.2 EN (SINTRAN III Monitor Calls)
 */

#ifndef MON_H
#define MON_H

#include "mon_types.h"
#include "mon_log.h"
#include <stddef.h>

/* =========================================================================
 * INITIALIZATION
 * ========================================================================= */

/* Initialize the MON subsystem. Call once at startup. */
void mon_init(void);

/* Shutdown and cleanup */
void mon_shutdown(void);

/* =========================================================================
 * MON CALL DISPATCH
 *
 * Main entry point - called when CALL/CALLG targets segment 31.
 * ========================================================================= */

/**
 * Dispatch a MON call to its handler.
 *
 * @param ctx  Fully populated MonContext with:
 *             - cpu/machine pointers
 *             - mon_number (from address offset)
 *             - arg_count and arg_addresses (from CALL/CALLG)
 *             - Memory access callbacks
 *
 * @return     MON_SUCCESS or MON_ERROR
 *
 * After call, check:
 *   - ctx->halt_requested: CPU should halt (LEAVE or unimplemented)
 *   - ctx->break_requested: Should break into debugger
 *   - ctx->halt_reason: Human-readable reason for halt
 */
MonResult mon_dispatch(MonContext* ctx);

/* =========================================================================
 * MON CALL INFORMATION
 * ========================================================================= */

/* Get MON call name by number (e.g., 9 -> "TIME") */
const char* mon_get_name(uint32_t mon_number);

/* Get MON call long name (e.g., 9 -> "GetBasicTime") */
const char* mon_get_long_name(uint32_t mon_number);

/* Get MON call octal string (e.g., 9 -> "11B") */
const char* mon_get_octal(uint32_t mon_number);

/* Get implementation status */
MonImplStatus mon_get_status(uint32_t mon_number);

/* Check if MON call is implemented (status >= IN_PROGRESS) */
int mon_is_implemented(uint32_t mon_number);

/* Check if MON call is validated (status == VALIDATED) */
int mon_is_validated(uint32_t mon_number);

/* Get registry entry for a MON call (NULL if not found) */
const MonRegistryEntry* mon_get_entry(uint32_t mon_number);

/* Get registry entry by short name or long name (case-insensitive, NULL if not found) */
const MonRegistryEntry* mon_get_entry_by_name(const char* name);

/* =========================================================================
 * IMPLEMENTATION STATUS QUERIES
 * ========================================================================= */

/* Count MON calls by status */
int mon_count_by_status(MonImplStatus status);

/* Get total number of registered MON calls */
int mon_get_total_count(void);

/* Iterate over MON calls by status (callback receives each entry) */
typedef void (*MonEnumCallback)(const MonRegistryEntry* entry, void* user_data);
void mon_enumerate_by_status(MonImplStatus status, MonEnumCallback callback, void* user_data);

/* Print list of MON calls by status to log */
void mon_list_by_status(MonImplStatus status);

/* =========================================================================
 * UNIMPLEMENTED MON BEHAVIOR
 * ========================================================================= */

/* Set behavior when unimplemented MON is called */
void mon_set_unimpl_behavior(MonUnimplBehavior behavior);
MonUnimplBehavior mon_get_unimpl_behavior(void);

/* Set behavior when in-progress MON is called (separate from unimplemented) */
void mon_set_inprogress_behavior(MonUnimplBehavior behavior);
MonUnimplBehavior mon_get_inprogress_behavior(void);

/* =========================================================================
 * PARAMETER ACCESS HELPERS
 *
 * Use these from within MON handlers to read/write parameters.
 * ========================================================================= */

/* Read a 32-bit word from parameter at index */
uint32_t mon_read_param_word(MonContext* ctx, int idx);

/* Read a 64-bit double-word from parameter at index */
uint64_t mon_read_param_dword(MonContext* ctx, int idx);

/* Read a byte from parameter at index */
uint8_t mon_read_param_byte(MonContext* ctx, int idx);

/* Read a 16-bit halfword from parameter at index */
uint16_t mon_read_param_halfword(MonContext* ctx, int idx);

/* Write a 32-bit word to parameter at index */
void mon_write_param_word(MonContext* ctx, int idx, uint32_t value);

/* Write a 16-bit halfword to parameter at index */
void mon_write_param_halfword(MonContext* ctx, int idx, uint16_t value);

/* Write a 64-bit double-word to parameter at index */
void mon_write_param_dword(MonContext* ctx, int idx, uint64_t value);

/* Write a byte to parameter at index */
void mon_write_param_byte(MonContext* ctx, int idx, uint8_t value);

/* =========================================================================
 * STRING HELPERS
 * ========================================================================= */

/**
 * Read a SINTRAN string from parameter (direct address, 0x27 terminated).
 *
 * Use this when the parameter IS the string (not a descriptor).
 * String is terminated by 0x00, 0x27 ('), or 0xFF.
 *
 * @param ctx    MON context
 * @param idx    Parameter index
 * @param buf    Output buffer
 * @param max    Maximum bytes to read (including null terminator)
 * @return       Actual string length (not including null)
 */
int mon_read_sintran_string(MonContext* ctx, int idx, char* buf, int max);

/**
 * Read a string from a descriptor [Length:4][Pointer:4] format.
 *
 * Used by FORTRAN-500 and Pascal compilers. The parameter points to
 * an 8-byte descriptor containing the string length and pointer.
 * String is terminated by 0x00, 0x27 ('), 0xFF, or the length limit.
 *
 * @param ctx    MON context
 * @param idx    Parameter index
 * @param buf    Output buffer
 * @param max    Maximum bytes to read (including null terminator)
 * @return       Actual string length (not including null), or -1 on error
 */
/* A text of len bytes as a C string in buf (at most max - 1 characters): it ends at the first
 * 0, apostrophe (047B) or 377B, and trailing spaces are dropped. The length is returned. */
int mon_text_to_cstring(const uint8_t* src, uint32_t len, char* buf, int max);
/* The descriptor's text with trailing spaces dropped (a name). */
int mon_read_descriptor_string(MonContext* ctx, int idx, char* buf, int max);
/* The descriptor's text as it is, trailing spaces kept (a text to print: 32B OutMessage). */
int mon_read_descriptor_text(MonContext* ctx, int idx, char* buf, int max);
/* Where a text OUTPUT argument's bytes go: the address inside it when the argument is a
 * [length:4][pointer:4] descriptor (length 1 to 10000, pointer not 0, the test the
 * descriptor readers make), else the argument address itself (the text in place). The ND
 * Linker (256B) and ADA-COMPILER-A00 (214B) pass descriptors; SINTRAN III wrote at the
 * pointer in them. That a text in place starts with words failing the test is inference. */
uint32_t mon_text_out_address(MonContext* ctx, int idx);

/* =========================================================================
 * STARTING A PROGRAM FROM MON 317B UECOM
 *
 * A 317B line whose name shortens a :DOM of user SYSTEM starts that program,
 * and SINTRAN III does not go back to the caller (measured, nd-lang
 * docs/measurements/moncall-317b-2026-11-30.md). ndmonlib ends the caller; the
 * frontend registers this function to start the program at `dom_path` with
 * `args` as its command buffer once the caller has stopped. Returns 0 when it
 * will start it, anything else when it cannot (the caller then stops by name).
 * ========================================================================= */
typedef int (*MonExecuteCommandFn)(void* cpu, void* machine, const char* dom_path,
                                   const char* args);
void mon_set_execute_command(MonExecuteCommandFn fn);

/* =========================================================================
 * SINTRAN COMMANDS FROM A PROGRAM (MON 70B CallCommand)
 *
 * The frontend that runs the program registers who carries out a command line; both
 * nd500x and the nd-lang host runtime use mon_command_run (ndmon/mon_command.h).
 * Contract: 0 = carried out as SINTRAN III does (any message printed by the runner);
 * any other value = not carried out, nothing done, and `why` says what is missing:
 * 70B then stops the program by name. With no runner registered 70B stops too.
 * ========================================================================= */
typedef int (*MonCallCommandFn)(void* cpu, void* machine, const char* command,
                                char* why, size_t why_max);
void mon_set_call_command(MonCallCommandFn fn);

/* =========================================================================
 * PROGRAM START FROM AN ND-100 PROGRAM (MON 70B and 317B, ND-100 form)
 *
 * The frontend's starter: `name` is the first word of the line (upper case), `args` the rest of
 * the line from the space after the name, as the started program reads it from device 0.
 * Returns 0 when it will start that program once the caller has ended, 1 when no program has
 * that name and none starts with it, any other value when it cannot tell or cannot start it
 * (the caller then stops by name). The front end must start it with the loader it uses for its
 * own run command.
 * ========================================================================= */
typedef int (*MonStartProgramFn)(const char* name, const char* args);
void mon_set_start_program(MonStartProgramFn fn);

/* =========================================================================
 * OUTPUT TO ANOTHER TERMINAL
 *
 * What a program writes to a terminal that is not its own (2B, 22B, 24B, 162B and 504B of a
 * terminal whose output part it has reserved with 122B, or of the error device 2 away from the
 * console): the bytes for the window of terminal_no, as they come out there (no parity bit). Called
 * on the thread that makes the call, with the caller's session served. It must not wait for the
 * window: a byte it cannot take is the host's to hold or to drop, as is one for a terminal with
 * no window. A session on the list may have its own (MonSessionHooks.terminal_output). Without
 * either the call stops by name.
 * ========================================================================= */
typedef void (*MonTerminalOutputFn)(void* host, uint16_t terminal_no, const uint8_t* bytes, size_t count);
void mon_set_terminal_output(MonTerminalOutputFn fn, void* host);

/**
 * Write a string to parameter address.
 *
 * @param ctx    MON context
 * @param idx    Parameter index
 * @param str    String to write
 * @return       Bytes written
 */
int mon_write_string(MonContext* ctx, int idx, const char* str);

/* =========================================================================
 * ERROR HANDLING HELPERS
 * ========================================================================= */

/* Set K flag and error code in I1 register */
void mon_set_error(MonContext* ctx, int32_t error_code);

/* Set K=0 (success) */
void mon_set_success(MonContext* ctx);

/* Request halt (used by MON 0 LEAVE, and by every case that stops by name).
 *
 * The reason is what the user sees on the screen: plain words, in the call's and the case's own
 * terms, never a bug number, a probe name, a file or function name of this library (test
 * user_texts, tools/check_user_texts.py). The halt also writes one log line (MON_LOG_INFO) with
 * the source file and line that asked for it; the bug number of a case stopped by name is in a
 * comment at that line, so the log leads to it. mon_request_halt is a macro so the line is the
 * caller's; mon_request_halt_at is the function. */
void mon_request_halt_at(MonContext* ctx, const char* reason, const char* file, int line);
#define mon_request_halt(ctx, reason) mon_request_halt_at((ctx), (reason), __FILE__, __LINE__)

/* =========================================================================
 * HANDLER REGISTRATION (for generated handlers)
 * ========================================================================= */

/**
 * Register a MON handler.
 *
 * @param mon_number   MON number (decimal)
 * @param octal_str    Octal string (e.g., "11B")
 * @param name         Short name (e.g., "TIME")
 * @param long_name    Long name (e.g., "GetBasicTime")
 * @param description  Description
 * @param handler      Handler function
 * @param status       Implementation status
 * @param param_count  Expected parameter count
 */
void mon_register(
    uint32_t mon_number,
    const char* octal_str,
    const char* name,
    const char* long_name,
    const char* description,
    MonHandler handler,
    MonImplStatus status,
    uint8_t param_count
);

/**
 * Register a MON handler with parameter description.
 *
 * Same as mon_register but includes params_desc for detailed parameter info.
 *
 * @param params_desc  Parameter description (e.g., "[O] Result (INTEGER): ...")
 */
void mon_register_ex(
    uint32_t mon_number,
    const char* octal_str,
    const char* name,
    const char* long_name,
    const char* description,
    const char* params_desc,
    MonHandler handler,
    MonImplStatus status,
    uint8_t param_count
);

/* Register all handlers (called by mon_init, defined in mon_registry.c) */
void mon_register_all_handlers(void);

/*
 * A protect violation of an ND-100 program, as SINTRAN III's level 14 routine takes it
 * (IIC02, MP-P2-2.NPL 072140B; mon_323B_SegmentOverlay.c has every step and its source).
 * pgs is the page status register as the CPU set it (bit 14 permit violation, bit 15 fetch, bits
 * 9-0 page table << 6 | page). ctx->session is served for the length of the call; the page-table
 * hooks nd100_pit_read and nd100_page_own_copy are used.
 * 1: a write into a page of the program's reentrant segment that the segment lets be written; the
 *    program now has its own copy of the page, and the host restarts the instruction.
 * 0: not that case; SINTRAN III ends the program (9ERR #31 PERMIT VIOLATION, then ABOR).
 * -1: that case, and the host could not do it; why says what.
 */
int mon_nd100_protect_violation(MonContext* ctx, uint16_t pgs, char* why, size_t why_max);

/*
 * A page fault of an ND-100 program, as SINTRAN III's level 14 routine meets a page that lies in no
 * active segment of the program (mon_205B_Debug.c has the sources). pgs as for
 * mon_nd100_protect_violation; at is the address the fault stopped at (the fetch address for a
 * fetch). ctx->session is served for the length of the call.
 * 1: the program is ended with ERROR 14 OUTSIDE SEGMENT BOUNDS; text holds the terminal lines
 *    without the last line end ("\n  ERROR 14 AT <at>; OUTSIDE SEGMENT BOUNDS\nPAGE NO.: <page>"),
 *    measured on lane 2 after 205B function 0. The last error (321B function 7) for ERROR 14 is not
 *    measured: it is left so that the next program's function 7 stops by name.
 * 0: no active-segment change was made, the case is not this routine's (the host stops as before).
 * -1: an active-segment change was made and this fault was not measured; why says what.
 */
int mon_nd100_page_fault(MonContext* ctx, uint16_t pgs, uint16_t at, char* text, size_t text_max, char* why,
                         size_t why_max);

/*
 * The pages of a reentrant subsystem started from @ (mon_command_program gave
 * MON_COMMAND_START_REENTRANT and mon_command_reentrant_found the segment), after the host loaded the
 * program's own empty pages as for a two-bank :PROG (page tables 1 and 2). Every page of the segment
 * is entered as 323B enters an area page (overlay(), STRSEG: protect SGSTA AND 073777B, the
 * segment's own physical pages): segment page n at the call's page LOGAD - 100B + n, so with LOGAD
 * 100B pages 0-77B in page table 1 and 100B-177B in page table 2, as DUMP-PROGRAM-REENTRANT put Bank
 * 1 and Bank 2 there. RSEGM := the segment and MonProgram.subsystem_segment := the segment. Uses
 * the hooks nd100_segment_in_memory and nd100_pit_write. 0, or -1 with why.
 */
int mon_nd100_reentrant_enter(MonContext* ctx, unsigned segment, char* why, size_t why_max);

/* The registers an ND-100 program of the current session starts with: X T A D L B (xtadlb[0..5]) as
 * the program before it on the terminal had them at its MON 0. 1 and the words set when a program
 * ended so; 0 and xtadlb untouched when none did (the host's own start values then). A log-in keeps the
 * block (lane 2, nd-lang docs/measurements/lane-c-round6-2026-12-14.md); after a boot SINTRAN III has
 * what the pack held, which ndmonlib has no copy of. What a command such as DUMP-PROGRAM-REENTRANT leaves
 * is not modelled. Measured on lane 2, probe REGSA (mon_session.h, MonRtRegisterBlock). */
int mon_nd100_start_registers(uint16_t xtadlb[6]);

/* An ESCAPE stopped the current session's ND-100 program with these registers (P X T A D L S B, as
 * CPU level 1 held them): the next program of the terminal starts with them. SINTRAN III L07: ESCOP
 * 002170B stores the level-1 registers with SRB 10 into 144330B, the block whose word 0 the program
 * start (014220B) sets to the start address and whose other words the program starts with. Measured on
 * lane 2 with probe REGSW (BUGS M99). */
void mon_nd100_escape_registers(const uint16_t pxtadlsb[8]);

/* How SINTRAN III ends an ND-100 program that ran a privileged or an illegal instruction (its level 14
 * routine; the host's CPU stopped there instead of trapping). */
typedef enum MonNd100Error24 {
    MON_ND100_ERROR24_PRIVILEGED = 1,
    MON_ND100_ERROR24_ILLEGAL = 2
} MonNd100Error24;

/*
 * The ERROR 24 end of the current session's ND-100 program: text gets the line SINTRAN III prints on the
 * user's terminal, "\n  ERROR 24 AT" at in octal in 7 places "; PRIVILEGED INSTRUCTION\n" (or ILLEGAL
 * INSTRUCTION), line ends as "\n" for the host to send as it sends every line; at is the address the
 * line prints, the one after the instruction. The end is noted for the next program's 321B function 7
 * (mon_last_error_error24). Measured on lane 2: privileged, 100-ERRCOR-2339B's IOX at 004555B printed
 * "ERROR 24 AT   4556" (2026-12-09); illegal, 140177B, 141100B and 142501B (2026-12-02). Moved here from
 * nd100x's run library (nd-lang docs/ndmon-to-ndmonlib-2026-12-19.md). 0, or -1 for a kind not listed.
 */
int mon_nd100_error24(MonNd100Error24 kind, uint16_t at, char* text, size_t text_max);

/*
 * The end of the current session's ND-100 program, however it ended (MON 0B, a stop, an ERROR line,
 * ESCAPE), as the host's run of it finishes: pxtadlsb, when not NULL, are the registers ESCAPE stopped
 * the program with (mon_nd100_escape_registers); then the terminal's echo and break strategies go back
 * (mon_terminal_program_end). Moved here from nd100x's run library, in the same order.
 */
void mon_nd100_program_end(const uint16_t pxtadlsb[8]);


#endif /* MON_H */
