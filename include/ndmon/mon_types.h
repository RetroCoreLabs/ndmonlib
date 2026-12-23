/*
 * SINTRAN III Monitor Call Types and Structures
 *
 * libmon - Reusable MON call emulation library for ND-500
 *
 * Reference: ND-860228.2 EN (SINTRAN III Monitor Calls)
 */

#ifndef MON_TYPES_H
#define MON_TYPES_H

#include <stdint.h>
#include <stddef.h>

/* =========================================================================
 * MON CALL RESULT CODES
 * ========================================================================= */

typedef enum {
    MON_SUCCESS = 0,        /* Operation successful, K flag = 0 */
    MON_ERROR = 1           /* Operation failed, K flag = 1, error in I1 */
} MonResult;

/* =========================================================================
 * IMPLEMENTATION STATUS
 *
 * Used to track which MON calls are implemented and working.
 * Allows breaking/halting on unimplemented calls during development.
 * ========================================================================= */

typedef enum {
    MON_STATUS_NOT_IMPLEMENTED = 0,  /* Stub only - will break if called */
    MON_STATUS_IN_PROGRESS = 1,      /* Partially implemented - may break */
    MON_STATUS_VALIDATED = 2,        /* Fully tested and working */
    MON_STATUS_DEPRECATED = 3        /* No longer supported by SINTRAN.
                                      * Handler IS called (returns error 52
                                      * with K flag), but MOINF (312B)
                                      * reports the call as non-existent. */
} MonImplStatus;

/* =========================================================================
 * UNIMPLEMENTED MON BEHAVIOR
 *
 * Controls what happens when a MON call that isn't implemented is invoked.
 * ========================================================================= */

typedef enum {
    MON_UNIMPL_CONTINUE = 0,   /* Log warning and continue (return error) */
    MON_UNIMPL_BREAK = 1,      /* Break into debugger */
    MON_UNIMPL_HALT = 2        /* Halt CPU execution */
} MonUnimplBehavior;

/* =========================================================================
 * MON CALL CONTEXT
 *
 * Contains all information needed by a MON handler to execute.
 * Passed to every handler function.
 * ========================================================================= */

#define MON_MAX_ARGS 256

/* How a call's own wait ended (MonCallWait). */
typedef enum {
    MON_WAIT_WOKEN = 1,        /* something happened, or nothing did: the call looks again */
    MON_WAIT_TIMEOUT = 2,      /* the time limit passed */
    MON_WAIT_ABORTED = 3       /* the host ends the run: the call is not made again */
} MonWaitResult;

/*
 * A wait of a monitor call's own, for something that is not typed input. The handler asks for it
 * with mon_request_wait (mon_wait.h) and returns at once, without having given the call any
 * result; the run library then calls wait on the thread that runs the program, and makes the call
 * again from its start. No wake is lost: the host keeps a counter that every event (and every
 * abort) moves, under a lock. The handler reads it in the same look, under that lock, that found
 * nothing, and gives it as ticket; wait returns at once when the counter is not the ticket.
 */
typedef struct MonCallWait {
    /* On the program's thread. Waits until the counter moves away from ticket, or timeout_ms
     * has passed (-1: no limit; 0: looks and comes straight back). */
    MonWaitResult (*wait)(void* context, uint64_t ticket, int64_t timeout_ms);
    void*       context;       /* must be there until wait has returned */
    uint64_t    ticket;
    const char* reason;        /* what is waited for, a text that stays (logs, a program list) */
    int64_t     timeout_ms;
} MonCallWait;

struct MonSession;

typedef struct MonContext {
    /* The session (connected user) the call is made for; NULL: the console session.
     * mon_dispatch and mon_nd100_dispatch serve it for the length of the call (mon_session.h). */
    struct MonSession* session;

    /* CPU and machine pointers (opaque to libmon) */
    void* cpu;
    void* machine;

    /* MON call identification */
    uint32_t mon_number;        /* MON number (decimal form of octal) */
    uint32_t instruction_address; /* PC of the CALL instruction (for logging) */
    uint32_t return_address;    /* PC to return to after MON call */

    /* Arguments from CALL/CALLG instruction */
    uint32_t arg_count;                     /* Number of arguments */
    uint32_t arg_addresses[MON_MAX_ARGS];   /* Effective addresses of args */

    /* Memory access callbacks (set by host emulator) */
    uint32_t (*read_word)(void* cpu, uint32_t addr);
    void (*write_word)(void* cpu, uint32_t addr, uint32_t val);
    uint16_t (*read_halfword)(void* cpu, uint32_t addr);
    void (*write_halfword)(void* cpu, uint32_t addr, uint16_t val);
    uint8_t (*read_byte)(void* cpu, uint32_t addr);
    void (*write_byte)(void* cpu, uint32_t addr, uint8_t val);

    /* Physical memory access (bypasses the ND-500 data MMU). Used for fecall
     * packets, which are addressed by ND-100 WORD address: ND-500 byte address
     * = (nd100_word << 1) - private. Takes `machine` (ctx->machine), not cpu.
     * Word access is big-endian, matching ND-500 memory order. */
    uint32_t (*read_phys_word)(void* machine, uint32_t phys);
    void (*write_phys_word)(void* machine, uint32_t phys, uint32_t val);
    uint8_t (*read_phys_byte)(void* machine, uint32_t phys);
    void (*write_phys_byte)(void* machine, uint32_t phys, uint8_t val);

    /* Flag manipulation callbacks */
    void (*set_k_flag)(void* cpu, int value);
    void (*set_error_code)(void* cpu, int32_t code);

    /* Register access callbacks for return values */
    void (*set_i1)(void* cpu, uint32_t value);  /* I1/W1 register */
    uint32_t (*get_i1)(void* cpu);

    /* Time/instruction counter callback (for MON 11B GetBasicTime) */
    uint64_t (*get_instruction_count)(void* cpu);

    /* Segment allocation callback (set by host emulator) */
    int (*allocate_segment)(void* cpu, void* machine, uint8_t domain,
        uint32_t requested_segment, uint32_t segment_size_bytes,
        uint32_t* out_assigned_segment);

    /* Connect an open file as a data segment (412B FSCNT): allocate an
     * MMU/PST-backed segment and pre-load the file's bytes. writable selects
     * the capability access mode (from the file's open mode). */
    int (*connect_file_as_segment)(void* cpu, void* machine, uint8_t domain,
        uint32_t requested_segment, uint32_t access_type, int writable,
        const char* host_path, uint32_t file_size_bytes,
        uint32_t* out_assigned_segment);

    /* Flush a connected WRITABLE segment back to its host file, then drop the
     * mapping (413B FSCDNT, or closing a file that is still connected).
     * "Connect a file as a segment" is a mapping, not a copy: a program writes
     * the FILE through ordinary memory accesses, so without this everything it
     * builds there is lost. The ND Linker builds a whole :DOM this way and
     * issues no 120B WFILE for the domain body at all.
     * domain 0xFF means "the current executing domain (CED)". */
    int (*writeback_file_segment)(void* cpu, uint8_t domain, uint32_t segment,
        const char* host_path);
    void (*release_file_segment)(void* cpu, uint8_t domain, uint32_t segment);

    /* ND-100 page tables, for 323B SegmentOverlay (a reentrant segment's pages are mapped into the
     * program's page tables, not copied: SINTRAN III STRSEG, IP-P2-SEGADM.NPL 035352B, with the
     * ND-110 instruction REPT).
     * nd100_segment_in_memory: the segment's `pages` pages (1024 words each) in physical memory of
     * the machine, once for a segment number (a second call for the same number gives the same
     * pages, the words not written again, as SINTRAN keeps one copy of a reentrant segment's pages
     * for every program); 0 and the first physical page in *first_page, or -1 with why.
     * nd100_pit_write: page table `pit` (0-15), entry `page` (0-63) := protect (the upper word:
     * WPM RPM FPM WIP PGU ring) and phys_page (the lower word).
     * NULL on a host without ND-100 page tables: 323B with a segment stops by name. */
    int (*nd100_segment_in_memory)(void* cpu, unsigned segment, const uint16_t* words, unsigned pages,
                                   uint32_t* first_page, char* why, size_t why_max);
    void (*nd100_pit_write)(void* cpu, unsigned pit, unsigned page, uint16_t protect, uint32_t phys_page);
    /* nd100_swap_write: the program's swap copy is written: every page of its own (page tables 1
     * and 2) as it is now, kept by the host (SPLRE WSEGX 071134B). 0, or -1 with why.
     * nd100_page_back: page table `pit`, entry `page` points at the program's own page again, and
     * that page holds the swap copy's words (lane 2, nd-lang probe MONSO2: words written after
     * the copy are gone). 0, or -1 with why (no copy). */
    int (*nd100_swap_write)(void* cpu, char* why, size_t why_max);
    int (*nd100_page_back)(void* cpu, unsigned pit, unsigned page, char* why, size_t why_max);
    /* For a write into a reentrant segment's page (mon_nd100_protect_violation, mon_323B):
     * nd100_pit_read: page table `pit`, entry `page` as it is now (protect << 16 | physical page).
     * nd100_page_own_copy: the program gets its own copy of the page entry `page` of table `pit`
     * points at now: all its words, in the program's own page that the overlay took that entry
     * from (SPLRE took the area pages off the background segment); the entry then points there with
     * protect `protect`. 0, or -1 with why. Lane 2 (nd-lang probes MONSO3 and MONSO4): the write
     * is kept, the rest of the page reads the segment's words, and the segment itself is not
     * changed for the next program. NULL on a host without ND-100 page tables. */
    uint32_t (*nd100_pit_read)(void* cpu, unsigned pit, unsigned page);
    int (*nd100_page_own_copy)(void* cpu, unsigned pit, unsigned page, uint16_t protect, char* why,
                               size_t why_max);
    /* nd100_page_unwritten: page table `pit`, entry `page` goes back to the program's own page (the one the
     * overlay took that entry from, mon_323B), with the words of a swap area this run never wrote. Lane 2
     * (nd-lang probes MONSV, MONSW, MONSX, docs/measurements/reentrant-subsystem-start-2026-12-09.md section 7):
     * such a page reads words no one in the run wrote and is usable (222 written there read back 222). Those
     * words are the terminal's background segment on the disc: the swap copy the last program on that terminal
     * wrote, whichever program it was (nd-lang probes MONFW and MONSW, lane2-commands/SSW.cmds,
     * docs/measurements/reentrant-unwritten-page-2026-12-22.md: 000000B on a fresh pack, then MONFW's words
     * after MONFW wrote its swap copy with 323B 0). So the host keeps that copy per terminal across programs,
     * the same copy nd100_swap_write writes; 0 for a page no program has written there yet (ndmonlib BUGS M139).
     * 0, or -1 with why. NULL: 323B stops by name for such a page. */
    int (*nd100_page_unwritten)(void* cpu, unsigned pit, unsigned page, char* why, size_t why_max);

    /* Control flow signals (set by handler or dispatcher) */
    int halt_requested;         /* Request CPU halt (MON 0B LEAVE) */
    int break_requested;        /* Request debugger break */
    const char* halt_reason;    /* Human-readable halt reason */
    int program_ended;          /* with halt_requested: the program ended as SINTRAN III ends
                                 * it (MON 0B, or 317B starting another program), not a stop */
    int user_break;             /* with halt_requested: ESCAPE ended the program while it waited in
                                 * 1B, 310B or 503B, a user break (SINTRAN III prints USER BREAK AT
                                 * and the address of the MON; nd-lang docs/measurements/
                                 * terminal-settings-program-end-2026-12-07.md), not a stop */
    /* ESCAPE went to the program's own escape handler (300B), not a user break (BUGS.md M84). The
     * call is not committed and gives no answer: the run library continues the program at
     * escape_p with A, T, X and L set to escape_a, escape_t, escape_x, escape_l; D and B stay as
     * they were at the call. ND-100 values, measured on lane 2 (nd-lang docs/measurements/
     * user-escape-nd100-2026-12-07.md, probes EUSLA in 1B and EUSLB in 267B): A 4, T 4214B, X the
     * handler's address, L 177777B, D the program's D (EUSLB); the call did not come back. */
    int escape_to_handler;
    uint16_t escape_p, escape_a, escape_t, escape_x, escape_l;
    /* With escape_to_handler: when escape_set_d is set, D is set to escape_d too. ESCAPE while MONED
     * reads device 0 (1B) breaks MONED's own MON 1 in ETCI, and ETCI keeps its return address into
     * EDIT's loop in D (NDInsight L07 carve S3CP-PARSER TCI-ETCI.md: 027127B COPY SL DD, called from
     * 026124B), so the handler gets D 026125B (nd-lang probe MPAC on lane 2,
     * docs/measurements/round22-lane2-2026-12-13.md section 6). In every other state D stays. */
    int escape_set_d;
    uint16_t escape_d;
    /* With escape_to_handler: when escape_set_b is set, B is set to escape_b too. Only the ESC restart after
     * 60B 15B gives it (mon_nd500_escape_break_stop, BUGS.md M190). escape_b_host: set by the host before the
     * call when its run library applies escape_b; without it that restart stops by name instead. */
    int escape_set_b;
    uint16_t escape_b;
    int escape_b_host;

    /* Blocking-read suspend: a handler sets wait_requested when a terminal/INBT
     * read finds no input. The MON call is NOT committed - the CPU rewinds PC to
     * the CALLG and stops with STOP_WAIT_INPUT so the host can feed input and
     * resume, at which point the MON call re-executes. Models SINTRAN's
     * "the program waits if there is no bytes in the input buffer" semantics. */
    int wait_requested;         /* Request process-suspend (no input available) */
    uint32_t wait_device;       /* Logical device number the read was waiting on */

    /* A wait of the call's own in place of the console's, with wait_requested (mon_wait.h):
     * call_wait.wait NULL means the console's. wait_retry is 1 when the call was made again after
     * such a wait, at the same address; wait_result then says how the wait ended and wait_left_ms
     * what is left of its time limit (-1: it had none). All 0 on the first entry. */
    MonCallWait   call_wait;
    int           wait_retry;
    MonWaitResult wait_result;
    int64_t       wait_left_ms;
    /* A run library makes this call's waits on the program's thread, so a handler must not hold the
     * thread the calls are made on (mon_wait_enter); run_stop is its stop flag (NULL: none). */
    int           waits_made;
    volatile int* run_stop;

    /* Error reporting (set by handlers via mon_set_error) */
    int32_t error_code;         /* Error code from last MON call (CPU-agnostic) */
    int error_flag;             /* 1 if error occurred (maps to K flag) */

    /* 1 when the call came from an ND-100 program (set by mon_nd100_dispatch), 0 from the
     * ND-500. For the few work parts where SINTRAN III was measured to answer the two CPUs
     * differently and the calling form alone does not carry the difference (1B device 0). */
    int caller_nd100;

    /* 1 while 220B DirectOpen opens through 50B's work part for user SYSTEM or RT: the file's
     * own (owner's) tier decides the access, not the tier SYSTEM or RT would get as a public user
     * (manual ND-860228.2 EN 220B; measured on lane 2, nd-lang probe MONDA,
     * docs/measurements/moncall-220b-other-user-2026-12-10.md). */
    int open_owner_rights;

} MonContext;

/* =========================================================================
 * MON HANDLER FUNCTION TYPE
 *
 * Signature for all MON call handler functions.
 * ========================================================================= */

typedef MonResult (*MonHandler)(MonContext* ctx);

/* =========================================================================
 * MON REGISTRY ENTRY
 *
 * Describes a registered MON call handler.
 * ========================================================================= */

typedef struct {
    uint32_t mon_number;        /* MON number (decimal) */
    const char* octal_str;      /* Octal string (e.g., "11B") */
    const char* name;           /* Short name (e.g., "TIME") */
    const char* long_name;      /* Long name (e.g., "GetBasicTime") */
    const char* description;    /* Description from YAML */
    const char* params_desc;    /* Parameter description (e.g., "[O] BasicTime (LONGINT)") */
    MonHandler handler;         /* Handler function pointer */
    MonImplStatus status;       /* Implementation status */
    uint8_t param_count;        /* Expected parameter count */
    uint8_t nd100_compat;       /* 1 if compatible with ND-100 */
    uint8_t nd500_compat;       /* 1 if compatible with ND-500 */
} MonRegistryEntry;

/* =========================================================================
 * PARAMETER TYPES (from YAML)
 * ========================================================================= */

typedef enum {
    MON_PARAM_INTEGER = 0,      /* INTEGER (16-bit on ND-100, 32-bit on ND-500) */
    MON_PARAM_LONGINT = 1,      /* LONGINT (32-bit) */
    MON_PARAM_REAL = 2,         /* REAL (single precision float) */
    MON_PARAM_DOUBLE = 3,       /* DOUBLE (double precision float) */
    MON_PARAM_STRING = 4,       /* String descriptor */
    MON_PARAM_BYTE = 5,         /* BYTE (8-bit) */
    MON_PARAM_POINTER = 6       /* Pointer/Address */
} MonParamType;

/* Parameter I/O direction */
typedef enum {
    MON_PARAM_IN = 0,           /* Input parameter (I) */
    MON_PARAM_OUT = 1,          /* Output parameter (O) */
    MON_PARAM_INOUT = 2         /* Input/Output parameter (IO) */
} MonParamIO;

/* =========================================================================
 * MON HALT REASONS
 *
 * Why the CPU halted due to a MON call.
 * ========================================================================= */

typedef enum {
    MON_HALT_NONE = 0,
    MON_HALT_LEAVE = 1,             /* MON 0B LEAVE - normal program exit */
    MON_HALT_UNIMPLEMENTED = 2,     /* Unimplemented MON call */
    MON_HALT_IN_PROGRESS = 3,       /* In-progress MON call (optional halt) */
    MON_HALT_ERROR = 4              /* MON call error */
} MonHaltReason;

#endif /* MON_TYPES_H */
