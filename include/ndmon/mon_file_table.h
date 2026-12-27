/*
 * SINTRAN III File System Tables
 *
 * Tracks device reservations (MON 122/123) and open files (MON 50/43).
 * Used by file-related MON calls including ReadObjectEntry (41B).
 *
 * THREAD SAFETY: This module uses static global tables without mutex protection.
 * It is designed for single-threaded access only. If the emulator uses multiple
 * threads (e.g., debugger thread + execution thread), external synchronization
 * is required before calling any functions in this module.
 *
 * Reference: SINTRAN III System Supervisor (ND-830003)
 */

#ifndef MON_FILE_TABLE_H
#define MON_FILE_TABLE_H

#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <time.h>
#include "mon_types.h"
#include "mon_host_files.h"

/* SINTRAN logical device number ranges (from Appendix B) */
#define FILE_NUMBER_MIN     64   /* Octal 100 - start of mass storage files */
#define FILE_NUMBER_MAX     127  /* Octal 177 - end of mass storage files */
#define FILE_TABLE_SIZE     64   /* 127 - 64 + 1 */
#define MAX_DEVICES         2048 /* Max device number for reservations */
#define SINTRAN_PAGE_SIZE   2048 /* SINTRAN file system page size in bytes */

/* File type flags (from SINTRAN file system) */
#define FILETYPE_TERMINAL    (1 << 0)  /* T - Terminal file */
#define FILETYPE_PERIPHERAL  (1 << 1)  /* P - Peripheral file */
#define FILETYPE_SPOOLING    (1 << 2)  /* S - Spooling file */
#define FILETYPE_INDEXED     (1 << 3)  /* I - Indexed file */
#define FILETYPE_CONTIGUOUS  (1 << 4)  /* C - Contiguous file */
#define FILETYPE_ALLOCATED   (1 << 5)  /* A - Allocated file */
#define FILETYPE_MAGTAPE     (1 << 6)  /* M - Magnetic tape file */
#define FILETYPE_LIBRARY     (1 << 7)  /* L - Library file */
/* Temporary file: bit 8 of the file type word (object entry bytes 28-29). SINTRAN III sets it with
 * the indexed bit (word OR 000410B) in the body of SET-TEMPORARY-FILE and MON 233B (S3FS 120376B-120401B,
 * L07 carve, NDInsight tools/sintran-segment-carver/versions/L-VSX-500/re/mon-analysis/
 * 233B-SetTemporaryFile/README.md). FILE-STATISTICS then shows (INDEXED FILE)(TEMPORARY FILE). */
#define FILETYPE_TEMPORARY   (1 << 8)

/* Header bits for ObjectEntry */
#define HEADER_USED          (1 << 15) /* U - Entry used */
#define HEADER_WRITE_OPEN    (1 << 14) /* W - Currently opened for write */
#define HEADER_RESERVED      (1 << 13) /* R - Reserved */
#define HEADER_MODIFIED      (1 << 12) /* M - File modified */

/* Access mode codes (from OPEN MON call - per MASTER reference ND-860228.2 EN)
 *   0 = Sequential write
 *   1 = Sequential read
 *   2 = Random read or write
 *   3 = Random read only
 *   4 = Sequential read or write
 *   5 = Sequential write append
 *   6 = Random read or write common on contiguous files
 *   7 = Random read common on contiguous files
 *   8 = Random read or write on contiguous files (direct transfer for RT)
 *   9 = Random read, write append for WriteToFile
 */
#define ACCESS_SEQ_WRITE     0  /* Sequential write */
#define ACCESS_SEQ_READ      1  /* Sequential read */
#define ACCESS_RAND_RDWR     2  /* Random read or write */
#define ACCESS_RAND_READ     3  /* Random read only */
#define ACCESS_SEQ_RDWR      4  /* Sequential read or write */
#define ACCESS_SEQ_APPEND    5  /* Sequential write append */
#define ACCESS_RAND_RDWR_CTG 6  /* Random r/w common on contiguous */
#define ACCESS_RAND_READ_CTG 7  /* Random read common on contiguous */
#define ACCESS_RAND_RDWR_RT  8  /* Random r/w direct transfer for RT */
#define ACCESS_RAND_EXTEND   9  /* Random read, write append */

/* I/O flags for reservation (MON 122/123) */
#define IO_FLAG_INPUT        0
#define IO_FLAG_OUTPUT       1

/* SINTRAN string terminator */
#define SINTRAN_STRING_END   0x27

/* ObjectEntry - 64-byte file metadata structure */
typedef struct {
    uint16_t header;              /* Offset 0: Status bits */
    char object_name[16];         /* Offset 2: Filename (0x27 terminated) */
    char type[4];                 /* Offset 18: Extension (0x27 terminated) */
    uint16_t next_version;        /* Offset 22 */
    uint16_t prev_version;        /* Offset 24 */
    uint16_t access_bits;         /* Offset 26 */
    uint16_t file_type;           /* Offset 28 */
    uint16_t device_number;       /* Offset 30 */
    uint16_t reserved;            /* Offset 32 */
    uint16_t object_index;        /* Offset 34 */
    uint16_t current_open_count;  /* Offset 36 */
    uint16_t total_open_count;    /* Offset 38 */
    uint32_t date_created;        /* Offset 40 */
    uint32_t date_read;           /* Offset 44 */
    uint32_t date_written;        /* Offset 48 */
    uint32_t pages_in_file;       /* Offset 52 */
    uint32_t bytes_in_file;       /* Offset 56 */
    uint32_t file_pointer;        /* Offset 60 */
} ObjectEntry;

/* Reservation entry - tracks device reservations */
typedef struct {
    bool reserved_input;
    bool reserved_output;
    uint16_t owner_process;
    struct MonSession* input_session;   /* the session that holds it, NULL when not reserved */
    struct MonSession* output_session;
    /* A part reserved by 124B (ForceReserve) for an RT program that is not the caller: that program,
     * input_session/output_session NULL (nd-lang probe MONYK K, lane 2). NULL otherwise. */
    const struct MonRtProgram* input_rt;
    const struct MonRtProgram* output_rt;
} ReservationEntry;

/* The terminals of SINTRAN III have one datafield for a file that is open: here one record for
 * all sessions, made at the first open and gone at the last close (mon_file_table.c
 * share_answer). */
typedef enum { MON_SHARE_READ, MON_SHARE_COMMON, MON_SHARE_WRITE, MON_SHARE_UNKNOWN } MonShareState;

#define MON_RT_PATH_MAX 256 /* as OpenFileEntry.host_path: the path an open is made by */
typedef struct MonOpenFile {
    struct MonOpenFile*       next;
    unsigned                  opens;
    unsigned                  writers;  /* opens that may write */
    MonShareState             state;
    const struct MonSession*  last;     /* whose open was the last given; NULL: one that ended */
    uint64_t                  dev, ino; /* POSIX */
    char                      path[1024]; /* Windows: the full host path */
    /* The owner type of the opens (Ronny's answer to question 31, 2026-12-22: every open is flagged RT or not when
     * it is made): how many of the opens are an RT program's, and for the first of them its file number and host
     * path, which LIST-RTOPEN-FILES prints (SINTRAN's RT file table, LIRTO 006-S3FS 124002B). */
    unsigned rt_opens;
    uint16_t rt_number;
    char rt_path[MON_RT_PATH_MAX];
} MonOpenFile;

/* Open file entry - runtime tracking */
typedef struct {
    bool in_use;
    bool rt_owner; /* opened by an RT program (MonSession.rt_program set at the open), not a
                                     terminal's or a batch job's program: on SINTRAN's RT file table */
    bool is_scratch;              /* True if scratch file (delete on close) */
    bool is_terminal_scratch;     /* the terminal's scratch file (mon_open_terminal_scratch_file):
                                     closed like any file, never deleted */
    bool page_skipped;            /* more pages left out than holes[] keeps: the file's pages are not known
                                     (store_written_pages) */
    uint8_t hole_count;           /* the runs of whole pages a write past the end left out and no later write of
                                     this open has given back: [hole_first, hole_last], pages from 0 */
    uint32_t hole_first[8];
    uint32_t hole_last[8];
    ObjectEntry object_entry;
    uint32_t current_position;
    uint8_t access_mode;
    uint32_t block_size;          /* Block size for RFILE/WFILE (default 512) */
    uint32_t bytes_at_open;  /* the byte count on the pack while open: 41B gives it until the close */
    bool max_bytes_set;           /* True if MON 73B SMAX recorded a logical length
                                   * in object_entry.bytes_in_file to apply at CLOSE */
    bool seq_write_length;        /* True when object_entry.bytes_in_file is tracking this
                                   * session's MAX BYTE POINTER for a sequential-write
                                   * (access 0) open - SINTRAN's in-core datafield word 21B,
                                   * which such an open resets to -1. Starts at 0, is raised
                                   * by every write through mon_file_note_write(), and CLOSE
                                   * truncates the host file to it. */
    bool mapped_as_segment;       /* True if connected as segment (MON 412B) */
    uint32_t mapped_segment_no;   /* Logical segment number if mapped */
    uint8_t segment_access_type;  /* 0=read, 1=write, 2=read/write */
    char host_path[256];          /* Path to host file */
    MonHostFile* host_file;       /* The open file, through the host's file entry (mon_host_files.h):
                                   * a host folder's file, or a file in a mounted disc image (nd-lang
                                   * docs/entered-directories-2026-12-18.md section 4) */
    uint64_t host_pos;            /* Where the next sequential read or write of host_file goes
                                   * (mon_file_host_read/write; what the FILE* position was) */
    bool host_append;             /* Opened "ab" (access 5, 9): every write goes to the end */
    MonOpenFile* share;           /* the record of the open file; NULL: none is kept */
    int open_gen;                 /* Nesting generation that opened this file, so a
                                   * nested program's LEAVE closes only its OWN files
                                   * (>= current generation) and leaves the caller's
                                   * open. Set from the file-table generation on open. */
    bool is_terminal;             /* True when the slot is TERMINAL opened a second time
                                   * (50B): SINTRAN III gave it a file number of its own,
                                   * 130B, that stands for the own terminal (nd-lang probes
                                   * G5T2, G5TN; mon_file_table.c terminal_open). No host file. */
    bool parity_flag;             /* NAME.TYPE.xat says "ndfs.parity": true (mon_xat.h): SINTRAN
                                   * keeps the file with even parity in bit 7, the host copy is
                                   * plain. mon_file_host_read adds the bit, mon_file_host_write
                                   * strips it. Cleared for every open of the file when a program
                                   * writes a byte of odd parity to it. */
    bool parity_decide_at_close;  /* A new file (made by this open, or empty when opened for
                                   * writing): at close it is flagged when every byte has even
                                   * parity, else left raw (mon_file_table.c close_host_file). */
    bool permanent;               /* Set permanently open by 236B (SETPO 072465B sets bit 15 of the file entry's
                                   * word 7): close-all -1 and the program's end leave it open, -2 and a close
                                   * of its own number close it (FCL1 070003B-070011B in the L07 carve; lane 2,
                                   * probes MHPOA and MHPOB, BUGS M215). Cleared with the slot. */
    bool job_file;                /* The input or output file of a MODE job (RIFIL / ROFIL, or one a
                                   * job level saved): opened by the command processor, not by a
                                   * program. A program's end and close-all -1 leave it open; MODE
                                   * closes it itself (mon_mode.c). SINTRAN III VSX/500 L on lane 2:
                                   * after a program ended in a job, and after @CLOSE-FILE -1 in a
                                   * job, LIST-OPEN-FILES still showed the job's input and output
                                   * files, while a file the program opened, or one @OPEN-FILE opened
                                   * at the prompt, was closed (nd-lang
                                   * docs/measurements/program-exit-open-files-2026-12-09.md). */
    uint32_t nd500_number;        /* The number an ND-500 program gave in 50B's first argument
                                   * (2 to 77B), 0 when none. SINTRAN III VSX/500 L opened the file
                                   * under that number and the program then used it for the file
                                   * (nd-lang probe G50G on lane 2: 5 and 12B; FORTRAN-500-K02 with
                                   * its unit 12B, mon_file_number_resolve). Also 100B-177B, when that is
                                   * not the file's slot (the two spaces, docs/FILE-NUMBER-SPACES.md). */
    bool nd500_opened;            /* Opened by an ND-500 program's 50B: the file is in the ND-500 table,
                                   * under nd500_number, or under its slot when that is 0. */
} OpenFileEntry;

/* Initialization */
void mon_file_table_init(void);
void mon_file_table_reset(void);

/* Close every open file, writing back any still connected as a segment first
 * (mon_43B_CloseFile does this per-file; this covers the "close all" paths:
 * MON 0B LEAVE for background programs, and MON 43B CLOSE with FileNumber
 * -1/-2). ctx may be NULL (no writeback context available); segment-mapped
 * files are then just discarded, matching the old behavior. */
struct MonContext;
void mon_file_table_close_all_for_exit(struct MonContext* ctx);
/* A user break (ESCAPE) in a monitor call: the program ends (halt, user_break); an ND-100 program's files
 * are closed, the scratch file not (lane 2, nd-lang probe MPEH; BUGS.md M162 for what was not measured). */
void mon_end_program_user_break(struct MonContext* ctx);
/* ESCAPE taken inside a call: the user break (true), or stopped by name with a 300B handler on (false). */
bool mon_escape_ends_program(struct MonContext* ctx, const char* call);

/* The same, but the scratch file and the files of a MODE job (OpenFileEntry.job_file) stay open:
 * 43B CloseFile -1 and a program's end (mon_file_table.c). */
void mon_file_table_close_all_but_scratch(struct MonContext* ctx);

/* Marks an open file as a file of a MODE job (OpenFileEntry.job_file). mon_mode.c calls it for the
 * job's input and output files. A number that is not open is passed over. */
void mon_file_table_mark_job_file(int file_number);

/* The program ends as SINTRAN III ends it at MON 0B: its files closed with writeback, the scratch
 * file 100B left open, the CPU halted with reason, ctx->program_ended set. MON 0B, MON 400B and a
 * program started by 70B from another one end this way. */
void mon_end_program(struct MonContext* ctx, const char* reason);
/* The caller ends because it started another program: as mon_end_program, but its files stay open for that
 * program's own end to close (BUGS M42, lane 2 boot 673). */
void mon_end_program_started_another(struct MonContext* ctx, const char* reason);

/* 236B SetPermanentOpen: mark the open file file_number permanently open (OpenFileEntry.permanent). 0: marked;
 * 1: no file of the program is open under that number (nothing done). */
int mon_file_table_set_permanent(int file_number);

/* TERMINAL opened with 50B (file number 1, mon_file_open_ex) is closed: 43B on 1, -1 or -2,
 * and every close-all. */
void mon_file_table_close_terminal(void);

/* Reservation API (MON 122/123) */
int mon_reserve_device(uint32_t device_no, uint8_t io_flag, bool wait);
int mon_release_device(uint32_t device_no, uint8_t io_flag);
/* 124B for another RT program: reserves a free part of a device for RT program p (no session of its
 * own). 0 reserved; -1 the part is held, or the device is a terminal somebody uses; -52 bad io_flag. */
int mon_reserve_device_for_rt(uint32_t device_no, uint8_t io_flag, const struct MonRtProgram* p);
/* The RT program a part was reserved for by 124B (mon_reserve_device_for_rt); NULL when none. */
const struct MonRtProgram* mon_device_rt_holder(uint32_t device_no, uint8_t io_flag);
bool mon_is_device_reserved(uint32_t device_no, uint8_t io_flag);

/* Whether a part (0 input, 1 output) of a device number is one SINTRAN III can reserve: 1 yes, 0 no (no such device or
 * part, a file number), -1 not measured. The lane-2 pack's system: 122B (nd-lang probes MC28, MC32) and 140B (GTNU)
 * gave the same list. */
int mon_reservable_device(uint32_t device_no, uint32_t io_flag);

/* The session that has a part of a device, NULL for none. A terminal with a user is his, and the error device (2) is
 * the console's (140B of them: GTNR, GTNS). */
struct MonSession* mon_device_holder(uint32_t device_no, uint8_t io_flag);

/* SINTRAN abbreviated-name resolution (carved COMPS/GOBJI rules).
 * Given a literal host path <dir>/<NAME>.<TYPE> that does not exist verbatim,
 * scan its directory for a unique abbreviation match. Returns 0 and fills
 * resolved[] on a unique hit, -46 (no such file), or -47 (ambiguous). */
int mon_resolve_abbrev(const char* host_path, char* resolved, size_t resolved_size);

/* The carved name comparator COMPS (006-S3FS @041552) on two names in capitals with no
 * apostrophe: 2 the same name, 1 given is an abbreviation of stored (a start, or part by part
 * at each '-': P-O of PACK-ONE; an empty name too), 0 no match. 243B GetDirNameIndex matches the
 * directory name with it (nd-lang probes MONFH and MONFI on lane 2). */
int mon_sintran_comps(const char* given, const char* stored);

/* Delete a SINTRAN file: the one routine of 54B DeleteFile and of DELETE-FILE through 70B.
 * The name is checked with mon_check_sintran_name (mon_path.h), the user with the root's
 * user list (mon_config_get_user_index), the file found with the name code of 50B (the
 * user's folder, then the one abbreviation that fits).
 * Returns 0 when deleted; a SINTRAN error number (decimal, as MON_ERR_*) for the answers
 * SINTRAN III gave (nd-lang tests/moncall M70 cases 13 to 28): 021B illegal character,
 * 047B no such user, 070B another user's file, 056B no such file or no type, 057B
 * ambiguous, 074B no such version; or MON_FILE_DELETE_STOP with `why` set for what was not
 * measured (an open file, an unknown character, a name of SYSTEM's only, ...): the caller
 * stops the program by name. */
#define MON_FILE_DELETE_STOP (-1)
int mon_file_delete(const char* spec, char* why, size_t why_max);

/* RENAME-FILE. spec: the file as mon_file_delete takes it, with type :DATA when none is given, empty
 * for an empty parameter. new_name and new_type (in capitals, checked by the caller): an empty name
 * keeps the old one, an empty type is :DATA (only for an old :DATA), both empty change nothing. The
 * side file and the object index go with the file. Returns as mon_file_delete, and 076B the new name
 * is there (or the same), 105B the file is open (nd-lang docs/measurements/
 * sintran-command-lines-2026-12-02.md). */
int mon_file_rename(const char* spec, const char* new_name, const char* new_type, char* why,
                    size_t why_max);

/* The directory, user and object index of an open file (217B GetAllFileIndexes).
 * The user is the folder the file lies in (mon_path_owner); its directory and user index
 * and the file's object index come from USERS.JSON (mon_config_get_object_index, which
 * hands out a new object index the first time a file is asked for and stores it).
 * Returns 0 and the three numbers; a SINTRAN error number (decimal, as MON_ERR_*) as
 * SINTRAN III gave it for a number that is no open file (127B, 132B, 133B); or
 * MON_FILE_INDEXES_STOP with `why` set (a scratch file, a user not in a good USERS.JSON):
 * the caller stops the program by name. No host I/O is left to the caller. */
#define MON_FILE_INDEXES_STOP MON_FILE_DELETE_STOP
/* 274B GetFileIndexes: the directory, user and object index of the file named by spec (looked up as
 * mon_file_delete does; a name with no type is looked up as NAME:SYMB). The host keeps one version
 * of a file, so the caller gives the object index as the next version too. Returns 0 and the three
 * numbers; a SINTRAN error number (056B no such file, 021B, 047B, 057B, 074B); or
 * MON_FILE_INDEXES_STOP with why set (a case not measured, a bad USERS.JSON). */
int mon_file_indexes_of_name(const char* spec, unsigned* dir_index, unsigned* user_index,
                             unsigned* object_index, char* why, size_t why_max);
/* 237B SetFileAccess: the file named by spec (looked up as mon_file_delete does) gets the access
 * word (mon_file_rights.h) in its side file. The owner may always change it; another user gets
 * 070B without D in the tier that applies (nd-lang probes G50R and G50S, lane 2). Returns 0; a
 * SINTRAN error number (021B, 047B, 056B, 057B, 070B, 074B); or MON_FILE_DELETE_STOP with why
 * set for what was not measured. */
/* Which door the access is set through: the two differ for SYSTEM on another user's file (lane 2, 2026-12-23):
 * through 237B SINTRAN took it, through the command it refused a file with public NONE. */
typedef enum MonSetAccessDoor
{
    MON_SET_ACCESS_COMMAND = 0,     /* SET-FILE-ACCESS at the @ prompt or through 70B */
    MON_SET_ACCESS_MONITOR_CALL = 1 /* MON 237B SetFileAccess */
} MonSetAccessDoor;

/* keep_mask: the bits of the old word that stay (a tier given as an empty text). */
int mon_file_set_access(const char *spec, unsigned word, unsigned keep_mask, MonSetAccessDoor door,
                        char *why, size_t why_max);

/* One SINTRAN operation, set the access of a file, as both its doors take it: MON 237B SetFileAccess
 * and the command SET-FILE-ACCESS (@ prompt and 70B from an ND-100 program). letters: the public,
 * friend and own texts (mon_rights_letters: an empty text leaves that tier as it was). The letters
 * are read first, then the file (mon_file_set_access). Returns 0; 021B for a letter not taken; the
 * codes of mon_file_set_access; or MON_FILE_DELETE_STOP with why set. */
int mon_file_set_access_letters(const char *spec, const char *const letters[3],
                                MonSetAccessDoor door, char *why, size_t why_max);

/* One SINTRAN operation, mark a file temporary, as its doors take it: MON 233B SetTemporaryFile and
 * the command SET-TEMPORARY-FILE. The file type word (ndfs.file_type_flags in the side file) gets
 * FILETYPE_TEMPORARY and FILETYPE_INDEXED. Refused with 103B FILE TYPE ALREADY DEFINED when the word
 * has any of bits 0-11 set: an indexed file with pages, a contiguous file, a file already temporary
 * (the S3FS test at 120366B; lane 2, nd-lang docs/measurements/set-temporary-file-lane2-2026-12-13.md).
 * Returns 0; a SINTRAN error number (021B, 047B, 056B, 057B, 103B); or MON_FILE_DELETE_STOP with why
 * set for what was not measured. */
int mon_file_set_temporary(const char* spec, char* why, size_t why_max);

/* The checks of mon_file_set_temporary alone, nothing marked: 0 when the file could be marked, else the
 * same answers. */
int mon_file_find_for_temporary(const char* spec, char* why, size_t why_max);

/* SET-TEMPORARY-FILE of a name given in quotes: a new file is made with 0 pages and marked; a file that is
 * there gives MON_FILE_CREATE_EXISTS (FILE ALREADY EXISTS, lane 2 through 70B, nd-lang probe MPAE). Else as
 * mon_file_set_temporary. */
int mon_file_set_temporary_new(const char* spec, char* why, size_t why_max);

/* LIST-FILES, COPY-FILE and a program typed by name at the @ prompt, as SINTRAN III VSX/500 L
 * did them on lane 2 (nd-lang docs/measurements/sintran-commands-2026-12-02.md). Each returns
 * 0; a SINTRAN error number (decimal, as MON_ERR_*); or MON_FILE_DELETE_STOP with why set for
 * a case not measured (the caller stops by name). */

/* A user name as LIST-FILES (USER) takes it: the user whose name it is, else the one user it is
 * the start of ((UTIL) is UTILITY). 0 and the name in capitals; 047B when it fits no user;
 * MON_FILE_DELETE_STOP when it fits several. */
int mon_file_user_resolve(const char* given, char* user, size_t size, char* why, size_t why_max);

/* One file of a listing: "NAME:TYPE" and its object index (mon_config_get_object_index). */
typedef struct {
    char     name_type[100];
    unsigned object_index;
} MonFileListEntry;

/* The files of user (in capitals, a user in USERS.JSON) whose name and type start with name
 * and type (empty: any), in the order of their object index. A file of another user that the
 * logged-in user may not read is left out (an inference from one case, BUGS.md M45). */
int mon_file_list(const char* user, const char* name, const char* type, MonFileListEntry* out,
                  size_t max, size_t* count, char* why, size_t why_max);

/* One fact SINTRAN III keeps about a file (mon_file_info). */
enum {
    MON_FACT_UNKNOWN = 0, /* the file layer does not hold it: why says the reason            */
    MON_FACT_KNOWN = 1,   /* value                                                           */
    MON_FACT_NEVER = 2    /* a date SINTRAN III holds as 0 (never opened for read or write:
                           * FILE-STATISTICS prints no line for it)                          */
};
typedef struct {
    int         state;
    uint32_t    value;
    const char* why;      /* a fixed text when MON_FACT_UNKNOWN, else NULL                   */
} MonFileFact;

/* A true host time (not SINTRAN's date, which is 30 years back: mon_clock.h). */
typedef struct {
    int         state;        /* MON_FACT_KNOWN or MON_FACT_UNKNOWN                           */
    int64_t     value;        /* Unix seconds, UTC                                            */
    const char* why;          /* a fixed text when MON_FACT_UNKNOWN, else NULL                */
} MonHostTime;

/* What SINTRAN III keeps about a file, as @FILE-STATISTICS lists it (measured on lane 2, nd-lang
 * docs/measurements/sintran-commands-2026-12-02.md section 5). The three dates are packed ND date
 * words (mon_nd_date_unpack). Access and owner: mon_file_rights.h. */
typedef struct {
    uint32_t    object_index; /* FILE n; as LIST-FILES (USERS.JSON, handed out at first sight) */
    uint32_t    version;      /* 1: the host keeps one version of a file                      */
    MonFileFact bytes;        /* BYTES IN FILE                                                */
    MonFileFact pages;        /* PAGES: pages held on the pack, not the bytes rounded up      */
    MonFileFact created;      /* CREATED                                                      */
    MonFileFact last_read;    /* OPENED FOR READ (set at the open, not at a read)             */
    MonFileFact last_written; /* OPENED FOR WRITE (set at the open, not at a write)           */
    MonFileFact times_opened; /* OPENED n TIMES                                               */
    MonHostTime host_created; /* the true host time the file was made, when the side file has it */
    MonHostTime host_written; /* the host file's modification time now                        */
} MonFileInfo;

/* The facts about the file name_type ("NAME:TYPE", in full, no version) of user (in full, a user
 * of USERS.JSON). Returns 0; 047B (no such user); 056B (no such file);
 * MON_ERR_NOT_READ_ACCESS for another user's file the logged-in user may not read (which
 * FILE-STATISTICS leaves out); or MON_FILE_DELETE_STOP with why set (a side file that cannot be
 * read, a key of the wrong form, a name of another form, no object index). A fact that is not
 * held is MON_FACT_UNKNOWN in its field and does not fail the call. A file put in by
 * hand has its dates and count from its first open on (they are stored then); last_written shows
 * an edit on the host before an open has counted it. */
/**
 * @brief One file's block as FILE-STATISTICS prints it (lane 2, nd-lang docs/measurements/
 *        ue-installer-commands-lane2-2026-12-21.md sections 1 and 5.12; FILST, 006-S3FS 155500B).
 * @param user      the owner, in capitals
 * @param name_type "NAME:TYPE" in full
 * @param out       the block, each line ending CR LF
 * @param out_max   the size of out
 * @param out_len   the bytes put in out
 * @param why       the reason of a stop
 * @param why_max   the size of why
 * @return 0; a SINTRAN error number; or MON_FILE_DELETE_STOP with why set for a case not measured.
 */
int mon_file_statistics_block(const char *user, const char *name_type, char *out, size_t out_max,
                              size_t *out_len, char *why, size_t why_max);

int mon_file_info(const char* user, const char* name_type, MonFileInfo* out, char* why,
                  size_t why_max);

/* The 64-byte object entry of user's closed file name_type ("NAME:TYPE" in full) as the real
 * COSMOS file server sends it in its directory walk (BUGS.md M90). 0, or -1 with why set for a
 * word the file layer cannot give (an indexed file's pages, an unknown date, a file open now). */
int mon_file_walk_entry(const char* user, const char* name_type, uint8_t out[64], char* why,
                        size_t why_max);

/* MON 215B GetObjectEntry: the 64-byte object entry of the file with object_index of user_index
 * in directory dir_index, as lane 2 gave it to SYSTEM (nd-lang probes MONWE, MONWH): the entry
 * mon_file_walk_entry builds, with the file pointer's low 16 bits 0 (BUGS.md M108). 0;
 * MON_ERR_OBJECT_INDEX_TOO_LARGE (305B) for an index above 377B; MON_ERR_OBJECT_ENTRY_NOT_USED
 * (247B) for no file there, no such user or directory 1; MON_FILE_DELETE_STOP with why set for
 * what was not measured (a caller other than SYSTEM, a directory above 1, a file open now). */
int mon_file_object_entry_at(unsigned dir_index, unsigned user_index, unsigned object_index, uint8_t out[64],
                             char* why, size_t why_max);

/* MON 216B SetObjectEntry of the file at an index, from an entry as 215B gives it (L07 DWOBJ; nd-lang probe M2SOE).
 * 0 when taken; MON_ERR_NO_SUCH_FILE_NAME (056B) for a name or type other than the file's; MON_ERR_FILE_ALREADY_OPEN
 * (105B) for a file open now (carved, not measured); MON_FILE_DELETE_STOP with why for what is not measured or cannot
 * be kept here. */
int mon_file_set_object_entry_at(unsigned dir_index, unsigned user_index, unsigned object_index, const uint8_t in[64],
                                 char* why, size_t why_max);

/* MON 273B GetFileName: "NAME:TYPE;1'" of the file with object_index of user_index in directory
 * dir_index, found as 215B finds it (nd-lang probes MONRK, MONRL as SYSTEM). 0 with out and *out_len
 * set; MON_ERR_OBJECT_INDEX_TOO_LARGE (305B) above 377B; MON_ERR_OBJECT_ENTRY_NOT_USED (247B) for no
 * file or no user there; MON_ERR_DIRECTORY_NOT_ENTERED (026B) for directory 1; MON_FILE_DELETE_STOP
 * with why set for what was not measured (a caller other than SYSTEM, a directory above 1). */
int mon_file_name_at(unsigned dir_index, unsigned user_index, unsigned object_index, char* out, size_t out_max,
                     size_t* out_len, char* why, size_t why_max);

/* The pages a host file holds (host_path, the file itself): its side file's ndfs.pages_in_file
 * when there; else, for an indexed file (or one with no flags), its bytes rounded up to whole
 * 2048-byte pages (the owner's rule 2026-12-09, BUGS.md M90). 0, or -1 with why set (a file that
 * is not indexed with no pages in its side file, a side file that cannot be read). */
int mon_file_host_pages(const char* host_path, uint32_t* pages, char* why, size_t why_max);

/* Store an indexed (or unflagged) host file's pages, its bytes rounded up to whole 2048-byte
 * pages, in its side file as ndfs.pages_in_file; a file that is not indexed is left as it is.
 * The COSMOS file server calls it after it wrote a file. 0, or -1 with why set. */
int mon_file_store_pages(const char* host_path, char* why, size_t why_max);

/* The pages all files of all users of USERS.JSON hold, each by mon_file_host_pages. 0, or -1
 * with why set. */
int mon_file_pages_used(uint32_t* pages, char* why, size_t why_max);

/* The 42-byte directory entry of directory index 0 (PACK-ONE', pointers 0, free pages = a 1 GB
 * ceiling less mon_file_pages_used): the one routine for MON 244B GetDirEntry and the COSMOS file
 * server's remote GetDirEntry. 0; -1 an index other than 0; -2 the pages are not known; -3 the files
 * hold more than the ceiling (why set on each). */
#define MON_FILE_DIR_ENTRY_BYTES 42u
#define MON_FILE_DIR_CEILING_PAGES 524288u
int mon_file_directory_entry(uint32_t index, uint8_t entry[MON_FILE_DIR_ENTRY_BYTES], char* why, size_t why_max);

/* A packed ND date word: year - 1950 (6 bits), month (4), day (5), hour (5), minute (6), second
 * (6). The year is the low 6 bits read as 1950 to 2013, as FILE-STATISTICS printed 1996. */
typedef struct {
    int year, month, day, hour, minute, second;
} MonNdDate;
void mon_nd_date_unpack(uint32_t word, MonNdDate* out);

/** The ND date word of a host time (the form of the object and user entries). */
uint32_t mon_nd_date_of(time_t t);

/* COPY-FILE <destination>,<source>: dest_new is 1 when the destination was given in quotes (a
 * new file). On a refusal *bad_side is 1 (the destination) or 2 (the source), the name SINTRAN
 * III prints with the text. */
int mon_file_copy(const char* dest, int dest_new, const char* src, int* bad_side, char* why,
                  size_t why_max);

/* COPY-FILE with the other name on another system (the COSMOS file-access client,
 * src/cosmos/mon_fa_client.h; BUGS.md M91). mon_file_copy_in: the destination found or made as
 * mon_file_copy does it, then the bytes written in place of what it held. mon_file_copy_out: the
 * source found as mon_file_copy does it, its bytes into memory the caller frees. Both: 0, a
 * SINTRAN error number of the local name, or MON_FILE_DELETE_STOP with why (an open file, a file
 * kept with its parity bit stripped, a host fault). */
int mon_file_copy_in(const char* dest, int dest_new, const uint8_t* p, size_t n, char* why,
                     size_t why_max);
int mon_file_copy_out(const char* src, uint8_t** p, size_t* n, char* why, size_t why_max);

/* A program file is loaded (a :PROG or :BPUN started from @; mon_command_program calls it): as
 * SINTRAN III, the open count 1 up and the last-read date the clock's time, through the same
 * side-file keys as an open (nd-lang docs/measurements/program-load-object-entry-2026-12-09.md).
 * A file with none of the keys gets them first as a listing gives them. 0, or -1 with why set (a
 * side file that cannot be read or written, a count at 65535: not measured). */
int mon_file_program_loaded(const char* host_path, char* why, size_t why_max);

struct MonDomainInfo;

/* A domain placed on the ND-500 (mon_config_set_domain calls it with the domain the front end
 * placed). Measured on lane 2 as SYSTEM (nd-lang docs/measurements/domain-load-object-entry-2026-12-09.md,
 * probes MONWL and MONWM reading 215B before and after): a :DOM started with ND NAME, its open
 * count 1 up, the last-read date the clock's time, and bit 0 of the entry's word 0 set; an old-format
 * domain (DESCRIPTION-FILE:DESC with :PSEG and :DSEG) counted the DESC file and both segment files,
 * bit 0 set on the segment files only. The bit stayed set after other domains ran. A failure is
 * kept: mon_file_info then gives the counts of those types as not known, with why. */
void mon_file_domain_loaded(const struct MonDomainInfo* info);

/* 1 when a domain or segment file was placed on the ND-500 since this process started (the
 * entry's word 0 bit 0 above), else 0. */
int mon_file_held_by_nd500(const char* host_path);

/* Whether two host paths name the same host file, as an open's sharing check sees it: 1 the same, 0 not, -1 the
 * host cannot say which file one of them is. POSIX: by device and inode; a file only the host's file entry serves
 * (a file inside an entered disc image), which the local stat() cannot see but the host's stat says is there, by
 * its path, as the Windows build keys every file (BUGS.md M213). */
int mon_file_same_host_file(const char* a, const char* b);

/* The file a program name typed at the @ prompt (or after RECOVER) names: path of the file to
 * load. 056B NO SUCH FILE NAME, 057B AMBIGUOUS FILE NAME, 021B for a bad character. With no
 * type: :PROG, then (a sintranx addition, owner 2026-12-04, not SINTRAN III's behaviour) :SNX in
 * the same folders and order, where SINTRAN would answer NO SUCH FILE NAME. */
int mon_file_find_program(const char* spec, char* path, size_t path_max, char* why,
                          size_t why_max);

/* The owner's extension (2026-12-09), NOT SINTRAN III's behaviour: with on set, a program name
 * with no type that SINTRAN III would answer NO SUCH FILE NAME (no :PROG, no :SNX) also finds a
 * NAME:DOM, in the same folders, order and shortening as :PROG. Off by default: only a host that
 * runs a :DOM on the ND-500 (sintranx) turns it on; nd100x's shell would load it as an ND-100
 * program. Process-wide. */
void mon_file_set_program_dom(int on);

/* The owner's extension (2026-12-09), NOT SINTRAN III's behaviour: with on set, a program name
 * with no type that fits no :PROG also finds a NAME:BPUN, in the same folders, order and shortening
 * as :PROG, before :SNX and :DOM. On lane 2 a bare name with only a :BPUN gave NO SUCH FILE NAME
 * (nd-lang docs/measurements/bare-name-dom-2026-12-09.md), which is the answer when it is off. */
void mon_file_set_program_bpun(int on);

int mon_file_indexes(int file_number, unsigned* dir_index, unsigned* user_index,
                     unsigned* object_index, char* why, size_t why_max);

/* Open File API (MON 50/43) */
/* mon_file_open_ex also returns, beside the negated error numbers 50B maps:
 *   MON_OPEN_SIDE_FILE_BAD   - the side file NAME.TYPE.xat is not a JSON object, or holds
 *                              "ndfs.parity" as something else than true or false;
 *   MON_OPEN_PARITY_FLAG_BAD - the file is flagged "ndfs.parity" but a byte has bit 7 set.
 *   (MON_OPEN_SIDE_FILE_BAD also when the access word cannot be read: a bad "rights" key,
 *   or a bad default or friend list in USERS.JSON.)
 * Neither is a SINTRAN answer: 50B stops the program by name. */
#define MON_OPEN_SIDE_FILE_BAD   (-103)
#define MON_OPEN_PARITY_FLAG_BAD (-104)
/* The access word of the file refuses the access code (mon_file_rights.h): the SINTRAN error is
 * MON_OPEN_NO_RIGHT_BASE - the return (0106 Not write access, 0110 Not write and append access,
 * 0111 Not read access, 0113 Not read and write access). */
#define MON_OPEN_NO_RIGHT_BASE (-2000)
/* Another terminal has the file open: 155B and 156B (share_answer in mon_file_table.c) */
/* The host file is a FIFO, a socket or a device (mon_host_open): stops by name */
#define MON_OPEN_NOT_PLAIN (-110)
#define MON_OPEN_BY_OTHER (MON_OPEN_NO_RIGHT_BASE - 0155)
#define MON_OPEN_WRITE_BY_OTHER (MON_OPEN_NO_RIGHT_BASE - 0156)
/* The access code and the file's access word make a case not measured: 50B stops by name. */
#define MON_OPEN_RIGHTS_NOT_MEASURED (-105)
/* mon_translate_path refused the name (a '/' or '\', a user of dots only, a host path that does not
 * fit): nothing was opened, the name is never taken as a host path. 50B stops by name. */
#define MON_OPEN_NAME_REFUSED (-106)
/* The name's user is not in the root's user list (mon_user_match): 50B answers 047B NO SUCH USER
 * NAME IN MAIN DIRECTORY (nd-lang probe MONUN, lane 2, access codes 0 to 3). */
#define MON_OPEN_NO_SUCH_USER (-107)
/* The file is not there and its user (the name's, else the current one) has no pages reserved: 50B and
 * 220B answer 073B NO SPACE IN DEFAULT DIRECTORIES (GDEFD 055263B in 006-S3FS; nd-lang R232.cmds on lane 2). */
#define MON_OPEN_NO_SPACE_DEFAULT_DIR (-111)
/* An ND-500 open with 0 whose ND-100 number the ND-500 table already has, and no number 130B-177B free in that
 * table: SINTRAN III goes to a path at S3SM5 103071-103103 not measured (docs/FILE-NUMBER-SPACES.md). */
#define MON_OPEN_ND500_NUMBERS_FULL (-112)
/* A new empty file at host_path, with its access word and creator in its side file (the
 * creator's default file access, mon_file_rights.h). A scratch file (replace_scratch) that is
 * there is made again empty and gets no side file. 0; MON_FILE_CREATE_EXISTS when the file is
 * there; MON_FILE_CREATE_STOP with why set when it or its side file could not be written. */
#define MON_FILE_CREATE_EXISTS (-62)
/* The owner's object blocks are all full (lane 2: the 257th file of a user with one block; nd-lang
 * docs/measurements/user-file-limit-2026-12-18.md): the CREATE-FILE command prints 077B ATTEMPT TO CREATE TOO MANY
 * FILES. why holds the reason for the callers where that answer was not measured (they stop by name). */
#define MON_FILE_CREATE_TOO_MANY (-64)
#define MON_FILE_CREATE_STOP   (-1)
int mon_file_create_empty(const char* host_path, bool replace_scratch, char* why, size_t why_max);
/* The host side of the dump files (mon_dump.h), kept in this file layer.
 *
 * A new empty file NAME:TYPE of user, with the dates of a new file, that only the user may use:
 * access word own RWACD and nothing for friends and public, host file mode 0600 from the start
 * (on Windows: an access list with the user of this process alone). 0 and its host path; MON_FILE_CREATE_EXISTS; MON_FILE_CREATE_STOP with why. */
int mon_file_create_private(const char* user, const char* name, const char* type, char* path,
                            size_t path_max, char* why, size_t why_max);
/* Bytes at the end of a file that must hold `at` bytes now. 0, or -1 with why. */
int mon_file_host_append(const char* path, size_t at, const uint8_t* p, size_t n, char* why,
                         size_t why_max);
/* After the last of them: the side file's kept host time follows. 0 or -1. */
int mon_file_host_written(const char* path);
/* The first and last bytes of user's NAME:TYPE, its modification time and host path. 0, or -1
 * (not there, or shorter than either). */
int mon_file_host_ends(const char* user, const char* name, const char* type, uint8_t* first,
                       size_t first_n, uint8_t* last, size_t last_n, int64_t* mtime, char* path,
                       size_t path_max);
/* The dump folder (mon_dump.h, docs/dump-files.md), kept in this file layer.
 * Dumps are no SINTRAN files: they lie in a folder of their own beside the SINTRAN root,
 * <root>-DUMPS/<USER>/NAME.DUMP, outside every user's area, with no side file.
 *
 * The dump folder of user (upper case), into path. make: the folder and <root>-DUMPS are made
 * when they are not there, only the user of this process may use them (mode 0700; on Windows an
 * access list with that user alone). 0, or -1 with why. */
int mon_dump_host_folder(const char* user, bool make, char* path, size_t path_max, char* why,
                         size_t why_max);
/* A new empty file folder/NAME.DUMP that only the user of this process may use (mode 0600 from
 * the start; on Windows an access list with that user alone). 0 and its host path;
 * MON_FILE_CREATE_EXISTS; MON_FILE_CREATE_STOP with why. */
int mon_dump_host_create(const char* folder, const char* name, char* path, size_t path_max,
                         char* why, size_t why_max);
/* The names (without .DUMP) of the .DUMP files in folder, at most max. 0 (a folder that is not
 * there has none), or -1. */
int mon_dump_host_list(const char* folder, char (*names)[20], size_t max, size_t* count);
/* The first and last bytes of a file and its modification time. 0, or -1 (not there, or
 * shorter than either). */
int mon_dump_host_ends(const char* path, uint8_t* first, size_t first_n, uint8_t* last,
                       size_t last_n, int64_t* mtime);
/* Deletes the host file. 0 or -1. */
int mon_dump_host_delete(const char* path);
/* Bytes at the end of a file that must hold `at` bytes now. 0, or -1 with why. */
int mon_file_host_append(const char* path, size_t at, const uint8_t* p, size_t n, char* why,
                         size_t why_max);
/* A whole file, at most max bytes, into memory the caller frees. 0 or -1. */
int mon_file_host_load(const char* path, size_t max, uint8_t** p, size_t* n);
/* The host path of a file of the logged-in user named by spec (default_type when it names none),
 * looked up as mon_file_delete does: 0, a SINTRAN error number, or MON_FILE_DELETE_STOP. */
int mon_file_host_path(const char* spec, const char* default_type, char* path, size_t path_max,
                       char* why, size_t why_max);

/* As mon_file_host_path, but a file of another user named in brackets is found when the file's
 * access gives the logged-in user R (the file-rights layer, mon_rights_for_user); else
 * MON_ERR_NOT_DIRECTORY_ACCESS. For reading another user's file: lane 2's RT LOADER as SYSTEM read
 * (COSMOS-BASIC)COS-COSP-VSX-E02:BPUN (nd-lang rt-loader-cosmos-modes-lane2-2026-12-09.md). */
int mon_file_host_path_read(const char* spec, const char* default_type, char* path, size_t path_max,
                            char* why, size_t why_max);

/* mon_file_host_path_read with MON 50B's lookup: a name without a user that the own user does not
 * have is taken from SYSTEM when SYSTEM has that whole name (GFILI, measured for LOAD-BINARY). */
int mon_file_host_path_read_lookup(const char* spec, const char* default_type, char* path, size_t path_max,
                                   char* why, size_t why_max);
/** As mon_file_host_path_read_lookup, but another user's file is refused as MON 50B refuses that access code
 *  (mon_rights_open_error): LOAD-BINARY opens with access 1 and got NOT READ ACCESS (111B) on lane 2. */
int mon_file_host_path_open_lookup(const char* spec, const char* default_type, unsigned access_code, char* path,
                                   size_t path_max, char* why, size_t why_max);

/* A new file of `pages` pages, the checks in SINTRAN III's order (CreateFile, 006-S3FS MCRFI
 * 115430B; nd-lang docs/measurements/moncall-221b-pages-2026-12-02.md):
 *   the file is there                      MON_FILE_CREATE_EXISTS (076B)
 *   pages 0                                an indexed file, no page charged
 *   pages negative (32-bit)                MON_ERR_NO_CONTIGUOUS_SPACE (067B)
 *   the owner's used + pages over reserved MON_ERR_NO_MORE_PAGES (075B)
 *   no room for the pages                  MON_ERR_NO_CONTIGUOUS_SPACE (067B), the charge given back
 * Made: the owner's ndfs.pages_used grows by pages and the file's side file holds
 * ndfs.pages_in_file, so a delete gives them back. A refused create leaves no file. The file
 * holds 0 bytes either way. The owner is the user folder the file lies in. The owner's page
 * counts not in USERS.JSON, or a side file not written: MON_FILE_CREATE_STOP with why set.
 * The room on the pack is the host disk's free space in 2048-byte pages (an emulator choice:
 * the host folder has no pack and no runs of pages, so "contiguous" cannot be checked). */
int mon_file_create_pages(const char* host_path, bool replace_scratch, uint32_t pages, char* why,
                          size_t why_max);
/* Gives the pages of a file about to be deleted back to its owner: ndfs.pages_in_file of its
 * side file taken off the owner's ndfs.pages_used. 0 when given back or the side file has no
 * page count; -1 with why set when they could not be. */
int mon_file_release_pages(const char* host_path, char* why, size_t why_max);
int mon_file_open_ex(const char* filename, const char* filetype, uint8_t access_mode, int requested_file_no);

/* What the last open of this thread that returned MON_OPEN_NAME_REFUSED or MON_OPEN_SIDE_FILE_BAD failed on: the
 * file (host path or SINTRAN name) and the check, in words; "" otherwise. For 50B's stop text. */
const char* mon_file_open_why(void);
int mon_file_open(const char* filename, const char* filetype, uint8_t access_mode);
/* mon_file_open_ex for a call of an ND-500 program: an open with 11B then holds nothing. */
int mon_file_open_nd500(const char* filename, const char* filetype, uint8_t access_mode,
                        int requested_file_no);
/* The open of 220B DirectOpen for user SYSTEM or RT: as mon_file_open_ex (nd500 false) or
 * mon_file_open_nd500 (nd500 true), but the file's own (owner's) tier of its access word decides
 * the access, not the tier the user would get (measured on lane 2, nd-lang probe MONDA). */
int mon_file_open_owner_rights(const char* filename, const char* filetype, uint8_t access_mode,
                               int requested_file_no, bool nd500);
/* The session ends: an open it made last is nobody's from now on. */
void mon_file_session_gone(const struct MonSession* s);
int mon_file_close(int file_number);
/* The open files of the ending program that are connected as a segment: their count, and their host
 * paths joined by ", " into names (cut to names_max). ERROR 24 closes files with no MonContext, so such
 * a file is not written back there; the caller reports each by name (BUGS M189). */
int mon_file_table_segment_files_open(char* names, size_t names_max);

OpenFileEntry* mon_file_table_get(int file_number);

/* An open file kept plain with its parity in the side file ("ndfs.parity") made raw: the parity put back into
 * every byte on the host and the key taken out, for every open of it (as a write of a byte with odd parity does).
 * For a reader of the bytes as SINTRAN keeps them, such as a file connected as a segment (412B). Nothing for a
 * file that is not flagged. Returns 0, or -1 when the file could not be converted. */
int mon_file_table_make_raw(OpenFileEntry* entry);

/* The file number of the open file an ND-500 program named n (OpenFileEntry.nd500_number),
 * or n itself when no open file has that number. The ND-100 path: it reads 100B-177B as slots. */
int mon_file_number_resolve(int n);

/* The two file-number spaces (docs/FILE-NUMBER-SPACES.md). SINTRAN III keeps a number for every open file on the
 * ND-100 side (the slot, 100B-177B) and, for a file an ND-500 program opened with 50B, the number the program uses
 * (the one it asked for, or the slot). A file number an ND-500 program gives a monitor call is turned into the slot
 * ONCE, at the call's ND-500 entry, with this; everything after works with slots (ND-100 numbers), as commands and
 * ND-100 calls do. 100B-177B: the slot of the file the ND-500 table has under n; MON_FILE_NUMBER_NONE when it has
 * none but slot n holds a file an ND-500 50B opened under another number; else n. Any other n as it is. */
#define MON_FILE_NUMBER_NONE 0177777
int mon_file_number_nd500(int n);

/* A file opened with access code 10 or 11 (BUGS.md M23): SINTRAN III opened it for an ND-500
 * program, but what a transfer through it does is not measured. Every handler that moves
 * bytes through an open file stops the program by name for such an entry. */
#define MON_FILE_ACCESS_UNMEASURED(ctx, entry, call)                                          \
    do {                                                                                     \
        if ((entry) && (entry)->is_terminal) {                                                           mon_request_halt((ctx), call ": on the file number of a second TERMINAL open "                                       "(130B) was not measured on SINTRAN III");                           return MON_ERROR;                                                                        }                                                                                            if ((entry) && (entry)->access_mode > ACCESS_RAND_EXTEND) {                          \
            mon_request_halt((ctx), call ": a transfer through a file opened with access "   \
                                    "code 10 or 11 was not measured on SINTRAN III");        \
            return MON_ERROR;                                                                \
        }                                                                                    \
    } while (0)

/* 117B ReadFromFile and 120B WriteToFile on a file opened with access code 10 move bytes as on
 * one opened with access 2 (random read or write): FORTRAN-500-K02 under SINTRAN III VSX/500 L
 * opened its file with access 10 (OPEN STATUS='UNKNOWN'), wrote block 0 (2048 bytes) with 120B,
 * set the size with 73B, closed, opened again with access 10 and read block 0 back with 117B; the
 * file held the three records and the program printed them (lane-2 MON log, nd-lang
 * docs/measurements/fortran500-2026-12-02.md). Other transfers through code 10, and code 11,
 * still stop by name (MON_FILE_ACCESS_UNMEASURED). */
#define ACCESS_ND500_10 10u
#define ACCESS_ND500_11 11u
#define MON_FILE_ACCESS_UNMEASURED_BUT_10(ctx, entry, call)                                    \
    do {                                                                                     \
        if (!((entry) && (entry)->access_mode == ACCESS_ND500_10 && !(entry)->is_terminal)) \
            MON_FILE_ACCESS_UNMEASURED(ctx, entry, call);                                     \
    } while (0)

/* The device a file number stands for: 1 (the own terminal) when file_no is the number a
 * second TERMINAL open got (130B and up), else file_no itself. SINTRAN III VSX/500 L wrote 2B
 * OutByte on 130B to the terminal and answered 45B GetTypeRing and 263B GetDeviceType on it as
 * on file 1 (nd-lang probes G5TN, G5T2, docs/measurements/moncall-503b-130b-2026-12-01.md). */
uint32_t mon_file_terminal_device(uint32_t file_no);

/* True when name (no user, no type) is TERMINAL or an abbreviation of it (TERM, ...). SINTRAN III
 * took TERM as TERMINAL in 50B (probe G5TM case 4) and in 256B, which answered
 * (PACK-ONE:SYSTEM)TERMINAL:;1 for TERMINAL and TERM with any type (probe G256T). Callers try a
 * real file of that name first; which wins when both exist was not measured. */
bool mon_name_is_terminal(const char* name);

/* True when file_no is the number of a second TERMINAL open (see mon_file_terminal_device). */
bool mon_file_is_terminal_number(uint32_t file_no);

/* Call after a successful write, once entry->current_position has been advanced
 * past the written bytes. Raises the session max byte pointer
 * (object_entry.bytes_in_file) if the write extended the file - what SINTRAN's
 * write paths do to datafield word 21B. Every MON call that writes to a file
 * must call this, or an access-0 file will be truncated back at CLOSE to
 * whatever the last caller that did remember reached. */
void mon_file_note_write(OpenFileEntry* entry);

/* The byte path of every MON call that reads or writes an open file's bytes: fread / fwrite at
 * the host file's position, the same counts, with the parity flag applied (parity_flag above):
 * a read of a flagged file gives every byte with even parity in bit 7, a write strips it; a
 * write of a byte with odd parity to a flagged file takes the flag off the file first. No
 * handler reads or writes entry->host_file itself. Neither moves current_position. */
size_t mon_file_host_read(OpenFileEntry* entry, uint8_t* buf, size_t n);
size_t mon_file_host_write(OpenFileEntry* entry, const uint8_t* buf, size_t n);
/* The sequential place of an open file (what fseek, ftell, fflush and feof did on its FILE*): set it,
 * read it, push the bytes written to the host, and whether it is at or past the end of the file. */
int      mon_file_host_seek(OpenFileEntry* entry, uint64_t pos);
uint64_t mon_file_host_tell(const OpenFileEntry* entry);
int      mon_file_host_flush(OpenFileEntry* entry);
bool     mon_file_host_at_end(OpenFileEntry* entry);

/* The open file a block or size call (7B, 10B, 62B) works on, or NULL with the error set as
 * SINTRAN III gave it (nd-lang tests/moncall M62, probe MONPF): a number above 177777B 127B,
 * 1 (the own terminal) 133B, a number that is no open file 132B. */
OpenFileEntry* mon_file_for_transfer(MonContext* ctx, uint32_t file_no);

/* Reads block `block` (n bytes at block * n) of an open file into buf. Past the end of the
 * file: 022B No such page, as SINTRAN III gave for block 0 of a new, empty file (probe MONPF
 * case 07). A block that ends past the end of the host file is filled up with 0 (inference:
 * SINTRAN reads whole pages; what the rest of the page holds was not measured). Returns 0 or
 * the error code. */
int mon_file_read_block(OpenFileEntry* entry, uint32_t block, uint8_t* buf, uint32_t n);

/* Reads up to n bytes of an open file into buf, from block `block` (at block * block_size), or,
 * for block -1, from where the last transfer ended ("the next", 117B; probe MONPK case 02 on
 * lane 2 went on from the word after the last read, not from the next block). *got is the number
 * of bytes read, fewer than n at the end of the file. Nothing at the position: 022B No such page
 * for a block number, 003B End of file for -1 (117B's YAML, carve RFILE). Returns 0 or the
 * error code. */
/* Writes n bytes of buf to an open file at block `block` (block * block_size), or, for block -1,
 * at the byte after the last transfer. A write that starts after the end of the file first fills
 * the gap with 0, also when n is 0. Moves the position to the byte after the write. 0, or a
 * SINTRAN error code. */
int mon_file_write_at(OpenFileEntry* entry, int32_t block, uint32_t block_size, const uint8_t* buf,
                      uint32_t n);

/* The buffer check of the ND-500 file transfers 117B ReadFromFile and 120B WriteToFile, as
 * SINTRAN III VSX/500 L answered nd-lang probe G120 on lane 2 (a file opened WX, block size 512):
 * a buffer at an odd byte address is 1004B, an odd byte count is 1005B, and the address is
 * checked first (odd address and odd count gave 1004B; odd address and count 0 gave 1004B too).
 * Nothing is read or written and the position stays where it was (a write to block -1 after
 * the failed ones went on from the end of the last good write). Returns 0 or the error code.
 * Not measured: where this check stands against the file-number and access checks. */
int mon_nd500_transfer_area(uint32_t address, uint32_t count);

/* The number of bytes in an open file (its host file). 0, or a SINTRAN error code. */
int mon_file_size(OpenFileEntry* entry, uint32_t* size);

/* The file's byte count as GetBytesInFile (62B) gives it: the count set by 73B or by a write at
 * the byte pointer (mon_file_set_bytes_in_file) when one was set, else the host file's length.
 * 0, or MON_ERR_FILE_NOT_OPEN / MON_ERR_TRANSFER_ERROR. */
int mon_file_bytes_in_file(OpenFileEntry* entry, uint32_t* count);

/* Sets the byte count of an open file (73B SetMaxBytes, a 120B write at the byte pointer); the
 * close cuts the host file to it. */
void mon_file_set_bytes_in_file(OpenFileEntry* entry, uint32_t count);

int mon_file_read_at(OpenFileEntry* entry, int32_t block, uint32_t block_size, uint8_t* buf,
                     uint32_t n, uint32_t* got);

/* Writes n bytes from buf as block `block` (at block * n) of an open file; the file grows as
 * needed. Returns 0 or the error code. */
int mon_file_write_block(OpenFileEntry* entry, uint32_t block, const uint8_t* buf, uint32_t n);

/* File-ownership generation for nested (317B UECOM) program runs. Push before
 * running a nested program and pop after: files it opens are tagged at the
 * raised generation, and its MON 0B LEAVE closes only files at >= the current
 * generation, leaving the caller's files (scratch, sources) open. */
void mon_file_table_push_generation(void);
void mon_file_table_pop_generation(void);
bool mon_file_table_is_valid_file_number(int file_number);

/* ObjectEntry serialization */
void object_entry_to_buffer(const ObjectEntry* entry, uint8_t buffer[64]);

/* The object entry 41B gives of an open file, from what is kept: the side file's dates, open count,
 * access word and contiguous pages, USERS.JSON's indexes. 0; -2 the number is not open; -1 a side
 * file that cannot be read, with why set. What is not kept: BUGS.md M48. */
int mon_file_object_entry(int file_number, uint8_t buffer[64], char* why, size_t why_max);
void object_entry_from_buffer(ObjectEntry* entry, const uint8_t buffer[64]);

/* ObjectEntry initialization helpers */
void object_entry_init_terminal(ObjectEntry* entry, const char* name, uint16_t device_number);
void object_entry_init_file(ObjectEntry* entry, const char* name, const char* type,
                           uint32_t size_bytes, uint16_t file_type_flags);

/* Device classification (based on SINTRAN Appendix B) */
bool is_character_device(uint32_t dev);
/* 200B to 3777B: a number that answered 2B with 5 DEVICE NOT RESERVED on lane 2 (BUGS.md M10). */
bool mon_lane2_device_not_reserved(uint32_t dev);
bool is_mass_storage_file(uint32_t dev);

/* 117B and 120B from an ND-100 program on a number below 100B that is no file: P+1 with 174B Illegal parameter
 * (nd-lang probes MF117, MF119 and MF120 on lane 2). Sets the error and gives true when it is such a number. */
bool mon_file_number_refused_below_100(MonContext* ctx, uint32_t file_no);
bool is_terminal(uint32_t dev);   /* on the system's terminal list, 1 and the TADs too (mon_session.h) */

/* True for a logical device number 0 to 77B that SINTRAN III VSX/500 L has on the lane-2
 * pack (its LOGPH table, read live); false otherwise and for every number above 77B. */
bool mon_logical_device_defined(uint32_t dev);

/* Console I/O support (for INBT/OUTBT integration)
 * Character devices (0-63) and Terminals use these for I/O */
typedef struct {
    int (*read_char)(void* ctx);              /* Read single character */
    void (*write_char)(void* ctx, int ch);    /* Write single character */
    bool (*char_available)(void* ctx);        /* Check if input available */
    void* context;                            /* User context pointer */
    /* Optional: invoked when an ESCAPE (user-break) character is read on a
     * terminal whose escape is ENABLED (SINTRAN DFLAG.5IESC clear). The terminal
     * front-end implements the actual break/abort. May be NULL. */
    void (*user_break)(void* ctx, uint32_t device_no);
    /* Optional: BLOCK until at least one input character is available, then
     * return 1 (true). Used by an interactive front-end to honour SINTRAN's
     * "the program waits if there is no bytes in the input buffer" semantics
     * for a real terminal: when a blocking INBT/terminal read finds no input,
     * the run loop calls this to wait for the user instead of stopping. Returns
     * 0 if no input can ever arrive (e.g. EOF on a redirected stdin). NULL for
     * scripted/headless consoles, where the host decides on STOP_WAIT_INPUT. */
    int (*wait_for_input)(void* ctx);
    /* Optional: return the next available input byte WITHOUT consuming it, or
     * -1 if none is available right now (never blocks). Used by the run loop to
     * detect an asynchronous ESCAPE user-break while the program is computing
     * (not reading). A subsequent read_char must still return this same byte, so
     * that when ESCAPE is DISABLED the character stays in the stream as data.
     * NULL for consoles that cannot peek (no async break on those). */
    int (*peek_char)(void* ctx);
    /* Optional: throw away the input that was TYPED AHEAD at a terminal and not
     * read yet (13B ClearInBuffer). Never blocks. NULL for a console whose input
     * is a script - a pipe, a file, a MODE file, a host program's standard input -
     * where the bytes waiting are the next lines the script gives, not keys a
     * person pressed early. 13B leaves such input alone. Why: the real ND Linker
     * (LINKER-B01) calls 13B as its third monitor call and is run from MODE and
     * job files; a 13B that read the whole script away ended every scripted link
     * (nd500x --monitor with piped input, 2026-11-30). */
    void (*discard_typeahead)(void* ctx);
    /* Optional: the input bytes waiting right now - typed and not read yet - without
     * reading them and without waiting. Copies up to `max` of them, oldest first, to
     * `out` and returns how many are waiting (which can be more than `max`). A later
     * read_char still returns each of them. 313B InBufferState and 66B InBufferSpace
     * count with it (SINTRAN III gives the bytes waiting: nd-lang probes MC23, MC26,
     * MC27). NULL for a console that cannot tell: 313B and 66B are then refused by
     * name, never answered with a made-up 0. */
    size_t (*peek_waiting)(void* ctx, uint8_t* out, size_t max);
    /* Optional: BLOCK until a byte comes that peek_waiting has not shown yet, then
     * return 1; 0 when no byte can come any more. A read that waits for a whole line
     * (mon_console_line_waiting) asks for this, since wait_for_input returns at once
     * while bytes are already waiting and the read would be retried without end. NULL:
     * mon_console_wait_for_input falls back to wait_for_input. */
    int (*wait_for_new_input)(void* ctx);
    /* Optional: true when the bytes of this console are keys a person presses (a
     * terminal, a telnet line), false or NULL when they are a script (a pipe, a file, a
     * MODE file). Typed bytes go through the terminal driver step - echo, drop, break -
     * when they come in, as SINTRAN III's input driver does them (mon_terminal_input.h,
     * BUGS.md M36); a script's bytes when a read takes them. */
    bool (*is_typed)(void* ctx);
    /* Optional: true once the line to this terminal is gone for good - the host's input is
     * closed (end of a pipe or a file, a telnet client gone). SINTRAN III's hang-up: it sets
     * FLAGB bit 5LSTA ("line dead", MP-P2-TERM-DRIV) and every read then gives 316B "terminal
     * line is not connected", before the No Wait test and before the empty-buffer wait
     * (TTGET, 13-MRES-SINI 110606B..110614B; CHERR, RP-P2-MONCALLS 112314B..112316B). A
     * terminal has no end of file. NULL: the line is known gone when read_char gives the end
     * of the input (mon_terminal_input.h). */
    bool (*line_gone)(void* ctx);
    /* True when read_char gives the typed bytes with an even-parity bit in bit 7, as the terminal card
     * does on lane 2. A byte turned into a capital letter (52B bit 0) then has the capital's parity:
     * typed 341 342 143, read 101 102 303 (nd-lang probe GTCL). */
    bool even_parity;
    /* True when the console turns a typed byte into a capital letter (52B bit 0,
     * mon_terminal_in_byte) itself, when the byte is typed. SINTRAN III does it then: bytes
     * typed before 52B set the mode were read as typed, bytes typed while it was set came
     * as capitals after it was cleared (nd-lang probe GTOX, lane 2). When false the
     * conversion is made when ndmonlib takes the byte from the console (BUGS.md M55). */
    bool converts_when_typed;
    /* Optional: the terminal driver's echo of a typed byte, and the BEL (7) it sends in place of a
     * byte it drops (mon_terminal_input.c tin_step_in; 017-S3SMPIT 055227B..055251B), and the echo
     * of a line read by mon_feed_typed_line. A host that shows the echo apart from the program's
     * own output gives this. NULL: the echo goes to write_char, as every other output byte. */
    void (*write_echo)(void* ctx, int ch);
    /* Optional: BLOCK until more than `seen` input bytes are waiting (typed and not read), or until
     * timeout_ms has passed. 1 more bytes are waiting; 0 the time is up (or the host woke the wait);
     * -1 no byte can come any more. Never reads a byte. Made on the program's thread, as
     * wait_for_input. The wait of 104B (mon_clock_hold_call) waits on it, so that a byte typed during
     * the wait wakes the program at once: SINTRAN III's terminal driver looks at every typed byte when
     * it comes in and calls ESCAPE for an escape character (MP-P2-TERM-DRIV 054756B), and lane 2 gave
     * USER BREAK at once for an ESCAPE typed during a 104B (nd-lang
     * docs/measurements/type-ahead-2026-12-09.md section 2 case f). NULL: the wait is for the time
     * only, and an ESCAPE typed during it is seen after it. */
    int (*wait_for_input_until)(void* ctx, size_t seen, int64_t timeout_ms);
    /* Optional, for a console that sets converts_when_typed and takes typed keys on a thread where no
     * ndmonlib call may be made: called on the thread that makes the calls each time the own
     * terminal's capital-letter mode (52B bit 0) or its escape character is set for the session this
     * console belongs to, with the values now in force. The host keeps a copy and turns each typed
     * byte with mon_capital_when_typed (mon_terminal_state.h), which touches no SINTRAN state.
     * Also called once when the hook is put in (mon_console_capitals_now). */
    void (*capitals_changed)(void* ctx, bool on, uint8_t escape);
} ConsoleIO;

/* Whether a terminal read that ends at a break character or after `want` bytes
 * (0: only at a break) can take its bytes now, looked at through peek_waiting
 * without taking them. Each byte waiting goes through the terminal driver step on
 * a copy of the own terminal's words (mon_terminal_peek_char): a dropped byte is
 * not counted, a break byte ends the line. Returns 1 when a break character or
 * `want` kept bytes are waiting; 0 when the read must wait for more (the next
 * mon_console_wait_for_input then waits for a byte not yet seen); -1 when the
 * console cannot look (no console or no peek_waiting). */
int mon_console_line_waiting(size_t want);

/* Whether a RETURN (015B, parity bit ignored) is among the bytes waiting, looked at through
 * peek_waiting without taking them. 1 yes; 0 not yet (the next mon_console_wait_for_input then
 * waits for a byte not yet seen); -1 when the console cannot look. For reads that end at RETURN
 * whatever the program's break table says (50B with X 0). */
int mon_console_cr_waiting(void);

/* A terminal read that found no byte typed and waits: `at` is the address of its
 * monitor call, so the same call coming back is known. SINTRAN III wakes a program
 * waiting in 1B only for a break character (BUGS.md M35). Cleared by
 * mon_console_read_wait_clear, at the end of a program and when the console changes. */
void mon_console_read_wait_mark(uint32_t at);
int mon_console_read_waited(uint32_t at);
void mon_console_read_wait_clear(void);

/* Put the host terminal back as it was before mon_install_stdio_console made it raw.
 * A shell calls it when a program has ended and it reads its own lines again;
 * the next mon_install_stdio_console makes it raw again. Nothing when the console
 * never changed the terminal. */
void mon_console_stdio_restore(void);

/* The bytes waiting on the console in use (peek_waiting): `*in_buffer` is how many
 * there are, `*until_break` how many up to and including the first break character
 * of the own terminal's break table (mon_is_break_char), 0 when there is none.
 * Returns 1 when counted; 0 when there is no console, the console has no
 * peek_waiting, or more bytes wait than can be looked at (MON_CONSOLE_PEEK_MAX). */
#define MON_CONSOLE_PEEK_MAX 8192u
int mon_console_count_input(size_t* in_buffer, size_t* until_break);

/* Take back every byte the stdio console has read from the operating system and
 * not given to anyone: copies up to `max` of them to `out`, oldest first, removes
 * them, and returns how many were copied. 0 for every other console. A host that
 * reads its own command lines straight from stdin must call this first (see
 * mon_console_take_pushback below; this is the same for more than one byte). */
size_t mon_console_take_readahead(char* out, size_t max);

/* Give back to the stdio console bytes a host took with mon_console_take_readahead and did
 * not use: they are read before anything else, in the order given, as if never taken. A
 * host shell that took a whole line and more must give the rest back before it starts the
 * next program: on SINTRAN III the bytes typed after a command line stay in the terminal's
 * input buffer and the program started by that line reads them. Returns how many were
 * given back (fewer when the read-ahead buffer is full; 0 for every other console). */
size_t mon_console_give_back_readahead(const char* in, size_t n);
/* Poll the installed console for an asynchronous ESCAPE user-break. If the next
 * pending input byte is the interactive terminal's escape char AND escape is
 * ENABLED, consume it and return 1 (the run loop then aborts back to '@'). If
 * escape is disabled, or the pending byte is not the escape char, or nothing is
 * pending, the byte is LEFT in the stream and 0 is returned. Requires the
 * console to implement peek_char; returns 0 otherwise. */
int mon_console_poll_user_break(void);

/* ESCAPE into the program's own escape handler (300B SetEscapeHandling; BUGS.md M84).
 * mon_escape_handler_take: an ESCAPE was taken from the own terminal; when 300B has set a handler
 * on it, ctx is marked to continue there (MonContext.escape_to_handler) and 1 is given; 0 when no
 * handler is on (the caller makes its user break). mon_console_escape_to_handler: the same for an
 * ESCAPE waiting in the console while the call waits (267B): taken only when a handler is on,
 * else left for the reads and the ESCAPE poll. */
struct MonContext;
int mon_escape_handler_take(struct MonContext* ctx);
int mon_console_escape_to_handler(struct MonContext* ctx);
/* The LOCAL character into the handler 276B EnableLocal set (nd-lang probe LOCFB): when one is on and the
 * terminal's local character waits in the console, it is taken and ctx is marked as for an ESCAPE into a
 * 300B handler; 1 then, else 0. mon_local_char_of_terminal: 1 and the session terminal's local character
 * (0 on terminals 1 and 39, probe ELOCA, unless 227B set another), 0 for a program with no terminal. */
int mon_console_local_to_handler(struct MonContext* ctx);
int mon_local_char_of_terminal(uint8_t* ch);
/* mon_local_handler_take: the LOCAL character was taken from the own terminal; when 276B has set a handler,
 * ctx is marked to continue there as for an ESCAPE into a 300B handler and 1 is given, else 0.
 * mon_local_goes_to_handler: true when c is the own terminal's local character and a 276B handler is on;
 * the terminal driver then leaves it in the console for the handler (mon_tin_arrive), as it does ESCAPE.
 * mon_console_computing_to_handler: the program computes, in no MON call; the run library asks between
 * slices. ESCAPE with a 300B handler on, or the LOCAL character with a 276B handler on, waiting in the
 * console is taken and ctx marked to continue at the handler, with the registers measured in a wait
 * (nd-lang probes EUSLE and LOCFF on lane 2); 1 then, else 0 and nothing is taken. */
int mon_local_handler_take(struct MonContext* ctx);
bool mon_local_goes_to_handler(uint8_t c);
int mon_console_computing_to_handler(struct MonContext* ctx);

/* Reclaim a byte that the ESCAPE poll above peeked and nobody read: returns it
 * (already LF->CR translated) and clears it, or -1 if there is none. A host that
 * reads its own command lines directly from stdin - rather than through this
 * ConsoleIO - must call this FIRST and treat the result as the first character
 * of the line, or that byte is silently lost. Only the stdio console can hold
 * one; every other console peeks without consuming. */
int mon_console_take_pushback(void);

/* Match a host filename (e.g. "LINKER.DOM") against a SINTRAN NAME:TYPE file-spec
 * pattern (e.g. ":DOM", "LI:DOM", "LINK*") using the carved COMPS comparator - an
 * empty name or type matches any, '*' matches one char. NULL/empty pattern -> 1.
 * A side file (NAME.TYPE.xat, .xat.bad, .xat.tmp; mon_xat.h) never matches, 0.
 * Used by LIST-FILES to filter the listing the SINTRAN way. */
int mon_sintran_name_matches(const char* pattern, const char* host_base);

/* Block until the currently-installed console has input, honouring a blocking
 * terminal read. Returns 1 if input is now available, 0 if the console cannot
 * block (no wait_for_input handler) or input can never arrive. After
 * mon_console_line_waiting answered 0 it waits for a byte not yet seen
 * (wait_for_new_input) when the console has that. */
int mon_console_wait_for_input(void);

/* The same wait in two parts, for a host whose SINTRAN state lives on one thread and whose
 * programs run on others. mon_console_wait_begin, on the thread that owns the SINTRAN state and
 * with the session served, notes what to wait for; mon_console_wait_block then waits on any
 * thread. It reads only the note and calls the console's own wait, so other sessions' calls go
 * on meanwhile. The console's wait functions must be safe to call beside its other functions
 * from another thread; a host that ends a run makes them return (Nd100RunRequest and
 * Nd500RunRequest, stop_flag). */
typedef struct MonInputWait {
    int ready;                 /* 1: bytes are in already, nothing to wait for */
    int (*wait)(void* ctx);    /* the console's wait; NULL: it cannot wait */
    void* context;             /* its context */
} MonInputWait;

void mon_console_wait_begin(MonInputWait* w);

/* 1 when input is there, 0 when none can come any more or the console cannot wait. Inline, so
 * that it is no call into ndmonlib. */
static inline int mon_console_wait_block(const MonInputWait* w) {
    if (w->ready) return 1;
    return w->wait ? w->wait(w->context) : 0;
}

/* A program reads device 0 (the command buffer) after its command line is used up: SINTRAN
 * refills a background program's command buffer with the next line from its command input
 * device, the terminal. mon_feed_typed_line takes ONE line from the console of the served
 * session, echoes it, and loads it as the new command buffer; the caller then makes the read
 * again. It is not a fall-through inside INBT: that would take bytes from programs that mix
 * device-0 reads with device-1 / DVINST reads (the ND linker) and from MODE streams.
 * Each step takes what has come and never waits for a key; the caller waits between steps
 * (mon_console_wait_begin / mon_console_wait_block, on its own thread) and keeps the line so far
 * in a MonTypedLine that starts zeroed. A byte the terminal driver took in already (typed while
 * the program computed) comes first; it was echoed then. ESCAPE is looked for on each byte, since
 * the run loop's break poll does not run during the wait (71B DESCF / 72B EESCF honoured through
 * mon_is_escape_break). `got`: the wait before this step gave input (0: none can come any more).
 * Moved from nd500x src/mon/nd500_run.c (feed_command_line) unchanged, so the run libraries and
 * sintranx's .snx programs share one copy. */
typedef struct MonTypedLine {
    char   text[256];
    size_t n;
    int    any;    /* a byte of the line has been taken */
} MonTypedLine;

enum {
    MON_FEED_ESCAPE = -1, /* ESCAPE user break: the caller aborts the program */
    MON_FEED_ENDED  = 0,  /* end of input: nothing can ever arrive */
    MON_FEED_LINE   = 1,  /* a line was fed; the read is made again */
    MON_FEED_MORE   = 2   /* the line has no RETURN yet: wait, then call again */
};

int mon_feed_typed_line(MonTypedLine* l, int got);

void mon_file_table_set_console(ConsoleIO* console);

/* Returns the console I/O handler, or NULL if not set.
 * Callers must check for NULL before using the returned pointer. */
ConsoleIO* mon_file_table_get_console(void);

/* Queued Console I/O - for testing and scripted input.
 * Queues input to be read by MON calls like 1B (INBT) and 503B (DVINST).
 * Automatically installs a queue-based console handler.
 * Supports escape sequences: \r = CR, \n = LF */
void mon_queue_console_input(const char* input);

/* Clear the console input queue and output buffer */
void mon_clear_console_queue(void);

/* The queued console's line is gone (a hang-up): its line_gone answers true until
 * mon_clear_console_queue. For tests of the 316B path (nd-lang BUGS.md P14). */
void mon_queue_console_hang_up(void);

/* Get the console output that has been written (e.g., echo from MON 503B) */
const char* mon_get_console_output(void);
size_t mon_get_console_output_len(void);

/* Bytes left in the QUEUED console's input (the unit tests, the debugger's input
 * command), whichever console is in use. 313B and 66B do not use it: they count the
 * console in use with mon_console_count_input. */
size_t mon_get_console_input_remaining(void);

/* Bytes of the QUEUED console's input up to and including the first break
 * character, 0 if none. Like the one above, only the queue. */
size_t mon_get_console_input_until_break(void);

/* Standard I/O Console - uses stdin/stdout for interactive mode */
void mon_install_stdio_console(void);

/* The host looks at this flag, between the slices of a program and before each line it reads, and
 * ends its session itself when it is 1: a signal came (SIGHUP, the terminal is
 * gone; SIGINT; SIGTERM). Nothing but the flag is set in the signal handler, and a read that
 * waits ends (EINTR). A second signal, and any signal in a host that never called this, puts the
 * terminal back and ends the process the way the signal does by default: no exit and no atexit
 * function runs in a handler. A handler the host set before mon_install_stdio_console stays the
 * host's. Usable as Nd100RunRequest and Nd500RunRequest stop_flag. */
volatile int* mon_console_stop_flag(void);

/* Host path utilities for file operations */
void mon_build_host_path(const char* filename, char* host_path, size_t max_len);

/* Command buffer support (MON 12B SETCM)
 * THREAD SAFETY: These functions use static global state without mutex protection.
 * External synchronization required if accessed from multiple threads. */
const char* mon_get_command_buffer(void);
int mon_read_command_buffer_char(void);
void mon_reset_command_buffer_pos(void);
void mon_set_command_buffer(const char* command);

/* The command line has been read, its CR too: mon_read_command_buffer_char gives -1 from now on
 * (an ND-100 program's device 0 then reads the terminal, MON 1B). */
void mon_end_command_buffer(void);

/* ============================================================
 * Scratch File Support
 *
 * Scratch files are temporary files deleted when closed.
 * Files are numbered 64-127 (octal 100-177), assigned sequentially.
 * ============================================================ */

/**
 * Open a scratch file (temporary, deleted on close).
 *
 * Parameters:
 *   filename - SINTRAN filename (e.g., "(SCRATCH)SCRATCH64")
 *   filetype - File type/extension (e.g., "DATA")
 *
 * Returns: file number (64-127) on success, -1 on error
 */
int mon_open_scratch_file(const char* filename, const char* filetype);

/* Opens the scratch file as 100B when the configuration asks for it and it is not open; call it
 * before each program (MON 0B closes it). Returns 64 (100B), or -1 when not configured or on a
 * failure. The file is the session's terminal scratch file (mon_open_terminal_scratch_file). */
int mon_ensure_scratch_file(void);

/* Opens the terminal's scratch file of the session being served, (SCRATCH)SCRATCHnn:DATA with
 * nn the terminal number (MonSession.scratch_file), for random read and write. As in SINTRAN III
 * it is a lasting file: opened as it is (its pages kept), closed at a program's end like any
 * file, never deleted, and found again by the next program of the log-in; a log-out that wrote
 * it sets its bytes to 0 (mon_session_logout). A missing file is made empty (inference: SINTRAN
 * III's pack has SCRATCH05 to SCRATCH09 at 0 pages, never-used terminals). Returns the file number (64, 100B, when it is the first), or a
 * negative number on a failure. */
int mon_open_terminal_scratch_file(void);

/**
 * Check if a file is marked as scratch (delete on close).
 */
bool mon_is_scratch_file(int file_number);

/**
 * Close all scratch files and delete them.
 */
void mon_close_all_scratch_files(void);

/**
 * Register cleanup handler for atexit.
 *
 * Ensures all open files are closed and scratch files deleted
 * when the emulator exits.
 */
void mon_file_table_register_cleanup(void);

/**
 * Populate ObjectEntry from host file stats.
 *
 * Maps host file metadata to SINTRAN ObjectEntry structure:
 *   stat.st_size -> BytesInFile, PagesInFile
 *   stat.st_ctime -> DateCreated
 *   stat.st_atime -> DateRead
 *   stat.st_mtime -> DateWritten
 *
 * Parameters:
 *   entry - ObjectEntry to populate
 *   host_path - Path to host file
 *   sintran_name - SINTRAN filename (for ObjectName)
 *   sintran_type - SINTRAN extension (for Type)
 *
 * Returns: 0 on success, -1 on error
 */
int mon_populate_object_entry_from_host(ObjectEntry* entry,
                                         const char* host_path,
                                         const char* sintran_name,
                                         const char* sintran_type);

#endif /* MON_FILE_TABLE_H */
