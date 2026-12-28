/*
 * SINTRAN III File System Tables Implementation
 *
 * Implements device reservations and open file tracking for MON calls.
 *
 * Reference: SINTRAN III System Supervisor (ND-830003)
 */

#include "mon_command_priv.h"
#include "mon_file_table.h"
#include "mon_nd500_state.h"
#include "mon_terminal_input.h"
#include "mon_session.h"
#include "mon.h"
#include "mon_host_files.h"
#include "mon_path.h"
#include "mon_config.h"  /* mon_config_get_sintran_root for the SYSTEM abbrev fallback */
#include "mon_clock.h"
#include "mon_terminal_state.h"  /* mon_is_escape_break for the async user-break poll */
#include "mon_call_line.h"       /* mon_call_line_cancel at a program's end */
#include <string.h>
#include <limits.h>
#include <stdlib.h>
#include <strings.h>  /* strcasecmp */
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>  /* unlink */
#include <dirent.h>  /* SINTRAN abbreviated-name resolution */
#include <ctype.h>   /* toupper, mon_file_delete */
#include <errno.h>   /* mon_file_delete */
#include <fcntl.h>   /* open, mon_file_create_private */
#ifdef _WIN32
#include <windows.h> /* GetDiskFreeSpaceExA: the room on the host disk */
#else
#include <sys/statvfs.h> /* statvfs: the room on the host disk */
#endif
#include "mon_errors.h"
#include "mon_parity.h" /* the parity flag of a host file (ndfs.parity) */
#include "mon_xat.h"    /* NAME.TYPE.xat side files */
#include "mon_mode.h"   /* mon_mode_session_gone */
#include "mon_rt_loader.h"   /* mon_rt_loader_session_gone */
#include "mon_file_rights.h" /* the access word of a file and the open check */

#ifdef _WIN32
#define strcasecmp _stricmp
#endif

/* Forward declarations */
static uint32_t unix_to_nd_date(time_t t);
static int file_dates_sync(const char* host_path, char* why, size_t why_max);
static int file_is_open_for_write(const char* path);
static int file_dates_new(const char* host_path, char* why, size_t why_max);
static int file_dates_opened(const char* host_path, bool read, bool write, char* why, size_t why_max);

/* The tables are in the records of mon_session.h: the reservations in MonSystem (shared by
 * every user), the open files, the console and the command buffer in MonSession. */

/* Nesting generation for file ownership. A nested program (run via 317B UECOM)
 * bumps this on entry; files it opens are tagged with the raised value, and its
 * MON 0B LEAVE closes only files at >= the current generation - leaving the
 * caller's files open so the caller resumes cleanly. Top level = 0. */
void mon_file_table_push_generation(void) { mon_session()->file_generation++; }
void mon_file_table_pop_generation(void)  { if (mon_session()->file_generation > 0) mon_session()->file_generation--; }

/* Helper: Write 16-bit big-endian */
static void write_be16(uint8_t* buf, uint16_t val) {
    buf[0] = (val >> 8) & 0xFF;
    buf[1] = val & 0xFF;
}

/* Helper: Write 32-bit big-endian */
static void write_be32(uint8_t* buf, uint32_t val) {
    buf[0] = (val >> 24) & 0xFF;
    buf[1] = (val >> 16) & 0xFF;
    buf[2] = (val >> 8) & 0xFF;
    buf[3] = val & 0xFF;
}

/* Helper: Read 16-bit big-endian */
static uint16_t read_be16(const uint8_t* buf) {
    return ((uint16_t)buf[0] << 8) | buf[1];
}

/* Helper: Read 32-bit big-endian */
static uint32_t read_be32(const uint8_t* buf) {
    return ((uint32_t)buf[0] << 24) | ((uint32_t)buf[1] << 16) |
           ((uint32_t)buf[2] << 8) | buf[3];
}

/* Helper: Write SINTRAN string (0x27 terminated).
 * The source may be a FIXED field with no terminator when it fills the whole
 * field (16-char name / 4-char type per the SINTRAN object-entry layout), so
 * scan bounded by max_len and stop at either NUL or 0x27 - never strlen(). */
static void write_sintran_string(uint8_t* buf, const char* str, size_t max_len) {
    size_t len = 0;
    if (str) {
        while (len < max_len && str[len] != '\0' &&
               str[len] != (char)SINTRAN_STRING_END) {
            len++;
        }
    }
    if (len > 0) {
        memcpy(buf, str, len);
    }
    if (len < max_len) {
        buf[len] = SINTRAN_STRING_END;
    }
}

/* ============================================================
 * Initialization
 * ============================================================ */

/* The records of the files open in any session */
static bool share_same(const MonOpenFile* s, const MonOpenFile* want) {
#ifdef _WIN32
    return _stricmp(s->path, want->path) == 0;
#else
    /* A file keyed by its path (share_key: one only the host's file entry serves) is the same only as a file of
     * the same path; a path key never matches a device-and-inode key. */
    if (s->path[0] != '\0' || want->path[0] != '\0')
        return s->path[0] != '\0' && want->path[0] != '\0' && strcmp(s->path, want->path) == 0;
    return s->dev == want->dev && s->ino == want->ino;
#endif
}

/* The host's open file for a path, or NULL (mon_hf_open). */
static MonHostFile* hf_open(const char* path, const char* mode) {
    MonHostFile* f = NULL;
    return mon_hf_open(path, mode, &f) == 0 ? f : NULL;
}

/* Fills in which host file it is; fp NULL: by the path. 0 when the host cannot say. */
static int share_key(const char* host_path, MonHostFile* fp, MonOpenFile* want) {
    memset(want, 0, sizeof *want);
    /* By the path: the open file is the host's (a host folder's file or a file in a disc image), so
     * the path the file layer opened it by names it. */
    (void)fp;
#ifdef _WIN32
    return _fullpath(want->path, host_path, sizeof want->path) != NULL;
#else
    struct stat st;
    if (stat(host_path, &st) == 0) {
        want->dev = (uint64_t)st.st_dev;
        want->ino = (uint64_t)st.st_ino;
        return 1;
    }
    /* A file only the host's file entry serves (a file inside an entered disc image, sintranx "ndfs:<n>/USER/
     * NAME.TYPE"): the local stat() cannot see it and the host gives no device or inode (MonHostStat), so it is
     * known by its path, as the Windows build above knows every file. A file in an NDFS image has one path: its
     * directory entry (user, name, type) (BUGS.md M213; the NOTIS lane's ID install, lane 2 opened the floppy's
     * IN-DS-ID-EN-A00:INIT). */
    MonHostStat hs;
    if (mon_hf_stat(host_path, &hs) == 0 && hs.exists && strlen(host_path) < sizeof want->path) {
        snprintf(want->path, sizeof want->path, "%s", host_path);
        return 1;
    }
    return 0;
#endif
}

int mon_file_same_host_file(const char* a, const char* b) {
    MonOpenFile ka, kb;
    if (!share_key(a, NULL, &ka) || !share_key(b, NULL, &kb)) return -1;
    return share_same(&ka, &kb) ? 1 : 0;
}

static MonOpenFile* share_find(const MonOpenFile* want) {
    MonOpenFile* s = mon_system()->open_list;
    while (s && !share_same(s, want)) s = s->next;
    return s;
}

/* The record of a host file open in any session, or NULL. */
static const MonOpenFile* share_of_path(const char* host_path) {
    MonOpenFile want;
    return share_key(host_path, NULL, &want) ? share_find(&want) : NULL;
}

static void share_release(OpenFileEntry* entry) {
    MonOpenFile* s = entry->share;
    if (!s)
    {
        if (entry->in_use && entry->rt_owner && mon_system()->rt_opens_unlisted)
            mon_system()->rt_opens_unlisted--;
        entry->rt_owner = false;
        return;
    }
    entry->share = NULL;
    if (entry->rt_owner && s->rt_opens)
        s->rt_opens--;
    entry->rt_owner = false;
    if ((entry->object_entry.header & HEADER_WRITE_OPEN) && s->writers) s->writers--;
    if (s->opens > 1u) {
        s->opens--;
        return;
    }
    for (MonOpenFile** at = &mon_system()->open_list; *at; at = &(*at)->next) {
        if (*at == s) {
            *at = s->next;
            break;
        }
    }
    free(s);
}

void mon_file_session_gone(const MonSession* gone) {
    for (MonOpenFile* s = mon_system()->open_list; s; s = s->next) {
        if (s->last == gone) s->last = NULL;
    }
}

void mon_file_table_init(void) {
    memset(mon_system()->reservations, 0, sizeof(mon_system()->reservations));
    /* A file still open in the table is closed on the host before the table is emptied. A host calls
     * mon_init (which opens the terminal's scratch file) and then this again (nd100x does); emptying
     * the table without closing dropped the scratch file's host handle (LeakSanitizer, nd100x CI at
     * ndmonlib 8530406). The file itself stays on the disc, as it did. */
    for (int i = 0; i < FILE_TABLE_SIZE; i++) {
        OpenFileEntry* e = &mon_session()->open_files[i];
        if (e->in_use && e->host_file) {
            mon_hf_close(e->host_file);
            e->host_file = NULL;
        }
        share_release(e);
    }
    memset(mon_session()->open_files, 0, sizeof(mon_session()->open_files));
    /* Note: Don't reset mon_session()->console - it's an external hook that persists across init */
    mon_log(MON_LOG_INFO, "MON file table initialized");
}

void mon_file_table_reset(void) {
    /* Closes any open host files, then empties the table */
    mon_file_table_init();
}

/* End-of-session length, applied by EVERY close path - the explicit MON 43B
 * CLOSE below and the exit close-all above alike, because SINTRAN closes a
 * terminating program's files and the vendor programs that matter (the ND
 * linker, NC) exit without ever closing by number.
 *
 * Two independent reasons the host file may need shortening, both of which are
 * SINTRAN's in-core datafield word 21B reaching disk at close:
 *   - MON 73B SMAX recorded an explicit logical length.
 *   - The file was opened access 0 (sequential write), which resets the session
 *     max byte pointer, so the file ends up as long as this session wrote.
 * Real SINTRAN does the same store in FCL2@070132B at 071311B-071314B.
 *
 * Never applied to a scratch file (about to be unlinked) or a segment-mapped
 * one: segment bytes reach the host path through the writeback, which never
 * touches current_position, so bytes_in_file would be a stale count and
 * truncating to it would throw the whole output away. */
static void apply_close_length(OpenFileEntry* entry) {
    bool apply_seq_length = entry->seq_write_length && !entry->mapped_as_segment;

    if (!(entry->max_bytes_set || apply_seq_length)) {
        if (entry->seq_write_length && entry->mapped_as_segment) {
            mon_log(MON_LOG_DEBUG, "MON CLOSE: '%s' was opened for sequential write but is"
                    " segment-mapped - leaving its length alone", entry->host_path);
        }
        return;
    }
    if (!entry->host_file || entry->is_scratch) return;

    if (mon_hf_truncate(entry->host_file, (uint64_t)entry->object_entry.bytes_in_file) != 0) {
        mon_log(MON_LOG_WARN, "MON CLOSE: truncate('%s', %u) failed",
                entry->host_path, entry->object_entry.bytes_in_file);
    } else {
        mon_log(MON_LOG_DEBUG, "MON CLOSE: applied %s length %u to '%s'",
                entry->max_bytes_set ? "SMAX" : "sequential-write",
                entry->object_entry.bytes_in_file, entry->host_path);
    }
}

/* The parity flag of a file a program wrote, decided when it is closed (owner's decision
 * 2026-12-01, the RetroIO rule of TextParity/FileCopy): a NEW file - one this open made, or one
 * that was empty when it was opened for writing (a CREATE-FILE then OPEN) - whose bytes all have
 * even parity is stripped of bit 7 and gets "ndfs.parity": true in NAME.TYPE.xat; a file with a
 * byte of odd parity is left as it is, with no key. A file that had bytes when it was opened
 * keeps what it had: flagged stays flagged (its writes were stripped), raw stays raw. Never for
 * a scratch file (it is deleted). The host file must be closed. */
static void decide_parity_at_close(const char* host_path, bool decide) {
    if (!decide || !host_path[0]) return;
    char why[1200];
    int rc = mon_parity_flag_if_even(host_path, why, sizeof why);
    if (rc < 0) {
        mon_log(MON_LOG_WARN, "MON CLOSE: parity flag of '%s' not decided: %s", host_path, why);
    } else {
        mon_log(MON_LOG_DEBUG, "MON CLOSE: '%s' %s", host_path,
                rc ? "has even parity in every byte: stripped, flagged " MON_XAT_PARITY_KEY
                   : "has a byte with odd parity: left raw, not flagged");
    }
}

/* Closes the host file of an entry: the length rules of apply_close_length, then the parity
 * decision above. Every close path goes through here. */
static int file_type_word(const char* host_path, uint32_t* word, char* why, size_t why_max);

/* A temporary file (MON 233B, SET-TEMPORARY-FILE) loses its contents when it is closed after a read
 * (manual ND-60.128.5 SET-TEMPORARY-FILE). Measured on lane 2 (nd-lang probes MOYS, MOYV, MOYW,
 * docs/measurements/set-temporary-file-lane2-2026-12-13.md section 4), each file filled with 4852
 * bytes (3 pages) before, then MON 50B with the access code and MON 43B: code 1 (sequential read) and
 * code 3 (random read) left 0 bytes and 0 pages; codes 2, 4 and 5 kept the 4852 bytes; code 0 left 0
 * bytes and 3 pages, as an open for sequential write does to any file. The object entry and its
 * type word stay: FILE-STATISTICS still shows (INDEXED FILE)(TEMPORARY FILE) (STF1). */
static bool temporary_emptied_at_close(const OpenFileEntry* entry, const char* path) {
    uint32_t word = 0;
    char why[300];
    if (entry->is_scratch || entry->is_terminal || path[0] == '\0') return false;
    if (entry->access_mode != ACCESS_SEQ_READ && entry->access_mode != ACCESS_RAND_READ) return false;
    if (file_type_word(path, &word, why, sizeof why) != 0) return false;
    return (word & FILETYPE_TEMPORARY) != 0u;
}

/* The pages of an indexed file the program wrote, kept in its side file (ndfs.pages_in_file) at the close, so
 * FILE-STATISTICS can show them. Lane 2 (SYSTEM, MON lane low boots 25 and 26, WSL ~/mlow-keep): new indexed files
 * of 113, 22 and 50 bytes showed 1 PAGE; an indexed file keeps the pages it has had (FIVE:DATA, its 5000 bytes set
 * to 0 by an open with W, stayed 3 PAGES; sintran-commands-2026-12-02.md r2), so the count never goes down. A write
 * that left a page out needs a record of each page, which is not kept: when a page is still left out at the close
 * (hole_count, or page_skipped when more runs were left out than the entry keeps), ndmon.page_left_out is set and
 * ndfs.pages_in_file taken out, and FILE-STATISTICS stops by name from then on. ndfs.pages_in_file only ever holds
 * a number: every reader takes it as one (an earlier build wrote a text there, and the 244B walk stopped on it). A
 * page left out and written later in the same open (a linker writes its blocks out of order) is no hole: the
 * file's pages are then its bytes rounded up, as for any file written without one. A file that is not indexed
 * keeps the pages it was made with. */
static void store_written_pages(const OpenFileEntry* entry, const char* path) {
    char why[1200];
    uint32_t flags = 0, old = 0;
    MonHostStat st;
    const int rf = mon_xat_get_u32(path, MON_XAT_FILE_TYPE_FLAGS_KEY, &flags, why, sizeof why);
    if (rf < 0) { mon_log(MON_LOG_WARN, "MON CLOSE: the pages of '%s' not kept: %s", path, why); return; }
    if (rf == 1 && !(flags & FILETYPE_INDEXED)) return;
    if (entry->page_skipped || entry->hole_count != 0u) {
        if (mon_xat_set_bool(path, MON_XAT_PAGE_LEFT_OUT_KEY, 1, why, sizeof why) != 0 ||
            mon_xat_set_string(path, MON_XAT_PAGES_IN_FILE_KEY, NULL, why, sizeof why) != 0)
            mon_log(MON_LOG_WARN, "MON CLOSE: the pages of '%s' not marked: %s", path, why);
        return;
    }
    const int left = mon_xat_get_bool(path, MON_XAT_PAGE_LEFT_OUT_KEY, why, sizeof why);
    if (left != 0) return; /* a page left out at an earlier close: the pages stay not known */
    const int ro = mon_xat_get_u32(path, MON_XAT_PAGES_IN_FILE_KEY, &old, why, sizeof why);
    if (ro < 0) return; /* marked as not known before: it stays so */
    if (mon_hf_stat(path, &st) != 0 || !st.exists || st.size > UINT32_MAX) {
        mon_log(MON_LOG_WARN, "MON CLOSE: the pages of '%s' not kept: the host file's size is not known", path);
        return;
    }
    uint32_t pages = (uint32_t)((st.size + SINTRAN_PAGE_SIZE - 1u) / SINTRAN_PAGE_SIZE);
    if (ro == 1 && old > pages) pages = old;
    if ((rf == 0 && mon_xat_set_u32(path, MON_XAT_FILE_TYPE_FLAGS_KEY, FILETYPE_INDEXED, why, sizeof why) != 0) ||
        mon_xat_set_u32(path, MON_XAT_PAGES_IN_FILE_KEY, pages, why, sizeof why) != 0)
        mon_log(MON_LOG_WARN, "MON CLOSE: the pages of '%s' not kept: %s", path, why);
}

static void close_host_file(OpenFileEntry* entry) {
    char path[sizeof entry->host_path];
    snprintf(path, sizeof path, "%s", entry->host_path);
    const bool empty_it = temporary_emptied_at_close(entry, path);
    bool decide = entry->parity_decide_at_close && !entry->is_scratch && !entry->parity_flag;
    const bool wrote = (entry->object_entry.header & HEADER_WRITE_OPEN) && !entry->is_scratch &&
                       !entry->is_terminal && path[0];
    apply_close_length(entry);
    if (entry->host_file) {
        mon_hf_close(entry->host_file);
        entry->host_file = NULL;
    }
    share_release(entry);
    if (empty_it) {
        MonHostFile* f = hf_open(path, "wb");
        if (f) mon_hf_close(f);
        else mon_log(MON_LOG_WARN, "MON CLOSE: the temporary file '%s' could not be emptied", path);
    }
    decide_parity_at_close(path, decide);
    /* The program's own writes are no edit on the host: the host time as it is now, after the
     * file is closed, is the one kept. */
    if (wrote) {
        char why[1200];
        store_written_pages(entry, path);
        if (mon_xat_host_kept(path, why, sizeof why) != 0)
            mon_log(MON_LOG_WARN, "MON CLOSE: the host time of '%s' not kept: %s", path, why);
    }
}

static void close_all_files(MonContext* ctx, bool keep_scratch);

void mon_file_table_close_all_for_exit(MonContext* ctx) {
    close_all_files(ctx, false);
    mon_console_read_wait_clear();   /* a read that waited belonged to the program that ended */
    mon_session()->tmout_arm = 0u;   /* the 1B miss belonged to it too */
    mon_call_line_cancel();          /* a line read inside a call, and its question, too */
    mon_session()->command_ask_on = false;
}

/* 43B CloseFile -1: "close all files not permanently open" (ND-860228.2 EN, 43B); the scratch
 * file stays open. Under SINTRAN III VSX/500 L the first file a PLANC-500 program opened after
 * CloseFile -1 got number 101B, as before it: 100B, the scratch file, stayed in use (nd-lang
 * probe G5DA on lane 2, docs/measurements/moncall-50b-open-twice-2026-12-01.md). Files set
 * permanently open are not modelled. */
void mon_file_table_close_all_but_scratch(MonContext* ctx) {
    close_all_files(ctx, true);
}

int mon_file_table_set_permanent(int file_number) {
    OpenFileEntry* e = mon_file_table_get(file_number);
    if (!e || !e->in_use || e->is_terminal) return 1;   /* mon_file_table_get gives a slot, open or not */
    e->permanent = true;
    return 0;
}

void mon_file_table_mark_job_file(int file_number) {
    OpenFileEntry* e = mon_file_table_get(file_number);
    if (e && e->in_use) e->job_file = true;   /* mon_file_table_get gives a slot, open or not */
}

int mon_file_table_segment_files_open(char* names, size_t names_max) {
    int n = 0;
    size_t used = 0;
    if (names && names_max) names[0] = '\0';
    for (int i = 0; i < FILE_TABLE_SIZE; i++) {
        const OpenFileEntry* entry = &mon_session()->open_files[i];
        if (!entry->in_use || entry->open_gen < mon_session()->file_generation) continue;
        if (!entry->mapped_as_segment) continue;
        if (names && used + 1 < names_max) {
            const int w = snprintf(names + used, names_max - used, "%s%s", n ? ", " : "", entry->host_path);
            if (w > 0) used = (size_t)w + used < names_max ? used + (size_t)w : names_max - 1;
        }
        n++;
    }
    return n;
}

static void close_all_files(MonContext* ctx, bool keep_scratch) {
    /* TERMINAL opened by name is closed too (G5TM: after 43B -1 it opened again as 1). */
    mon_file_table_close_terminal();
    /* Same per-file writeback mon_43B_CloseFile.c does for a single explicit
     * close, applied to every still-open segment-mapped file. Without this,
     * a program that builds output by writing through a connected segment
     * (e.g. the ND LINKER writing a :DOM) loses everything on exit: MON 0B
     * LEAVE only halted the CPU (SINTRAN: "Background programs close all
     * files not set permanently open" was a doc comment, not code), and
     * MON 43B CLOSE's FileNumber=-1/-2 bulk path called mon_file_table_reset()
     * directly, bypassing the single-file writeback branch below it. */
    /* Close only files owned by the EXITING program (generation >= the current
     * one). A nested program (317B UECOM) thus flushes/closes its own output but
     * leaves the caller's files - notably the shared scratch and the caller's
     * open sources - intact, so the caller resumes cleanly instead of running on
     * closed handles (which used to overflow NC's stack right after codegen). */
    for (int i = 0; i < FILE_TABLE_SIZE; i++) {
        OpenFileEntry* entry = &mon_session()->open_files[i];
        if (!entry->in_use || entry->open_gen < mon_session()->file_generation) continue;
        if (keep_scratch && entry->is_scratch) continue;
        /* A MODE job's input and output files are the command processor's: a program's end and
         * close-all -1 left them open on lane 2 (OpenFileEntry.job_file). */
        if (keep_scratch && entry->job_file) continue;
        /* A file 236B set permanently open: close-all -1 and the program's end leave it open, -2 closes it
         * (FCL1 070003B-070011B: bit 15 of entry word 7 set and the argument -1, the file is passed over; lane 2,
         * probes MHPOA and MHPOB, BUGS M215). */
        if (keep_scratch && entry->permanent) continue;

        /* Segment-mapped output (e.g. a linker :DOM / CAT scratch) is written
         * back to its host file and released - same as a single 43B CLOSE. */
        if (entry->mapped_as_segment && ctx && ctx->writeback_file_segment && entry->host_path[0]) {
            uint32_t seg = entry->mapped_segment_no;
            int wrc = ctx->writeback_file_segment(ctx->cpu, 0xFF /* CED */, seg,
                                                  entry->host_path);
            if (wrc < 0) {
                mon_log(MON_LOG_WARN,
                        "mon_file_table_close_all_for_exit: write-back of segment %o to '%s' FAILED",
                        seg, entry->host_path);
            } else if (wrc > 0) {
                mon_log(MON_LOG_INFO,
                        "mon_file_table_close_all_for_exit: segment %o written back to '%s'",
                        seg, entry->host_path);
            }
            if (ctx->release_file_segment) {
                ctx->release_file_segment(ctx->cpu, 0xFF /* CED */, seg);
            }
        }

        close_host_file(entry);
        memset(entry, 0, sizeof(*entry));   /* free the slot */
    }
}

/* ============================================================
 * Device Classification (SINTRAN Appendix B)
 * ============================================================ */

bool is_character_device(uint32_t dev) {
    /* Octal 0-77 (decimal 0-63) = Character devices, except a number an ND-500 program
     * gave a file it opened (OpenFileEntry.nd500_number) */
    if (dev <= 63 && mon_file_number_resolve((int)dev) != (int)dev) return false;
    return dev <= 63;
}

/* The logical device numbers 0 to 77B that SINTRAN III VSX/500 L has on the lane-2 pack
 * (nd100x ND5000.IMG): bit 15 - (n mod 16) of word n / 16 set = a device.
 * How SINTRAN finds a logical number (LOGPH, resident 010376B, read with nd100-dis from the
 * carved SINTRAN-DATA common code): group n / 64 in the table at 004327B (044-S3IDPIT), group 32B
 * goes as 1 (the file numbers), groups above 37B give 0; the entry of n is the two words
 * 2(n mod 64) + 1 and + 2 from that group's start, in the physical bank held in LOGDB (006620B),
 * read with LDATX/LDXTX. Both words 0 = no such number. The group-0 table was read live on
 * lane 2 over the nd100x debugger on 2026-12-01 (LOGDB 1, group 0 at 136000B): word 0 = 100B,
 * the numbers with a datafield are 1, 2, 3, 7, 17B, 44B to 47B and 52B to 77B, every other
 * number below 100B has both words 0. The same split as 327B gave on every number below 100B
 * (nd-lang probe G32C: 133B for the first, 132B for the rest). These numbers come from how
 * the pack's SINTRAN was generated, so this is the table of that system. */
static const uint16_t sintran_logical_devices_0_77[4] = {
    0070401,   /* 0-17B:  1, 2, 3, 7, 17B */
    0000000,   /* 20B-37B: none */
    0007477,   /* 40B-57B: 44B-47B, 52B-57B */
    0177777,   /* 60B-77B: all */
};

bool mon_logical_device_defined(uint32_t dev) {
    if (dev > 077u) return false;
    return (sintran_logical_devices_0_77[dev >> 4] >> (15u - (dev & 017u))) & 1u;
}

/* The numbers from 200B to 3777B that answered 2B with 5 DEVICE NOT RESERVED from an ND-100
 * program on lane 2 (SINTRAN III VSX/500 L on the pack ND5000.IMG; nd-lang probes MONUE to MONUJ,
 * docs/measurements/moncall-2b-devices-200b-3777b-2026-12-11.md): devices of that system's
 * generation, as the table for 0 to 77B above. Pairs of first and last number. */
static const uint16_t lane2_not_reserved[][2] = {
    {0200u, 0235u},  {0276u, 0277u},  {0500u, 0500u},  {0540u, 0543u},  {01000u, 01005u},
    {01040u, 01052u}, {01236u, 01247u}, {01251u, 01251u}, {01253u, 01253u}, {01255u, 01255u},
    {01257u, 01257u}, {01261u, 01261u}, {01400u, 01411u}, {01540u, 01540u}, {01560u, 01560u},
    {03300u, 03311u},
};

bool mon_lane2_device_not_reserved(uint32_t dev) {
    for (size_t i = 0; i < sizeof lane2_not_reserved / sizeof lane2_not_reserved[0]; i++) {
        if (dev >= lane2_not_reserved[i][0] && dev <= lane2_not_reserved[i][1]) return true;
    }
    return false;
}

bool is_mass_storage_file(uint32_t dev) {
    /* Octal 100-177 (decimal 64-127) = Open mass storage files; also a number an ND-500
     * program gave a file it opened (OpenFileEntry.nd500_number) */
    if (dev <= 63 && mon_file_number_resolve((int)dev) != (int)dev) return true;
    return dev >= 64 && dev <= 127;
}

/* ============================================================
 * Reservation API (MON 122/123)
 * ============================================================ */

/* The log-out: SINTRAN III keeps a device reservation at the end of a program (0B, 65B, a privileged
 * instruction, ESCAPE) and gives it back at LOGOUT, STOP-TERMINAL and hang-up. Measured with
 * ND-100 programs (nd-lang docs/measurements/log-in-out-2026-12-02.md section 4, probe MONLO, lane
 * 2); an ND-500 program's 0B keeps it too, and the next program of the terminal reserves it again
 * with status 0 (probes G12R, G12V, G12W on lane 2). An ND-500 program's end by a fault: inference, as the
 * ND-100's. Those of the session served only: the table is shared by every session. */
static void release_session_reservations(void) {
    for (unsigned i = 0; i < MAX_DEVICES; i++) {
        ReservationEntry* entry = &mon_system()->reservations[i];
        if (entry->input_session == mon_session()) {
            entry->reserved_input = false;
            entry->input_session = NULL;
        }
        if (entry->output_session == mon_session()) {
            entry->reserved_output = false;
            entry->output_session = NULL;
        }
    }
}

/* A terminal somebody is logged in at is reserved by his background program for as long as he is: at
 * terminal 47B 122B of 1, the console with a user, gave -1 and of 47B 0; 123B of either returned
 * normally and 140B named the same background programs before and after (nd-lang probe GTNR, lane 2, input part;
 * GTNS, output part). 1 is the console's number here, not the own terminal. */
static MonSession* terminal_user(uint32_t device_no) {
    for (MonSession* o = mon_system()->sessions; o; o = o->next) {
        /* A terminal connected with nobody logged in is free: at 60B before ESC and after
         * LOGOUT 122B gave 0 and 140B named nobody; at ENTER, at PASSWORD and logged in 122B
         * gave -1 and 2B 5 (nd-lang probe GTOU, lane 2). */
        if (o->terminal_no == device_no && (o->logged_in || o->logging_in)) return o;
    }
    return NULL;
}

int mon_reserve_device(uint32_t device_no, uint8_t io_flag, bool wait) {
    if (device_no >= MAX_DEVICES) {
        mon_log(MON_LOG_WARN, "MON RESRV: Device number %u out of range", device_no);
        return -1;
    }

    if (io_flag > 1) {
        mon_log(MON_LOG_WARN, "MON RESRV: Invalid io_flag %u (must be 0 or 1)", io_flag);
        return -52;  /* Invalid parameter */
    }
    /* 2, the error device, is the console's terminal here too: -1 at 47B, 0 at the console (GTOT) */
    const MonSession* user = terminal_user(device_no == 2u ? 1u : device_no);
    if (user) return user == mon_session() ? 0 : -1;

    ReservationEntry* entry = &mon_system()->reservations[device_no];

    if (io_flag == IO_FLAG_INPUT) {
        /* a program of the session that has it may reserve it again (MONLO) */
        if (entry->reserved_input && entry->input_session != mon_session()) {
            if (!wait) {
                return -1;  /* Already reserved, don't wait */
            }
            /* In a real implementation, we would wait here */
            /* For now, just fail immediately */
            mon_log(MON_LOG_WARN, "MON RESRV: Device %u input already reserved", device_no);
            return -1;
        }
        entry->reserved_input = true;
        entry->input_session = mon_session();
        entry->input_rt = NULL;
    } else {
        /* a program of the session that has it may reserve it again (MONLO) */
        if (entry->reserved_output && entry->output_session != mon_session()) {
            if (!wait) {
                return -1;
            }
            mon_log(MON_LOG_WARN, "MON RESRV: Device %u output already reserved", device_no);
            return -1;
        }
        entry->reserved_output = true;
        entry->output_session = mon_session();
        entry->output_rt = NULL;
    }

    mon_log(MON_LOG_DEBUG, "MON RESRV: Reserved device %u (%s)",
              device_no, io_flag == IO_FLAG_INPUT ? "input" : "output");
    return 0;
}

int mon_reserve_device_for_rt(uint32_t device_no, uint8_t io_flag, const struct MonRtProgram* p) {
    if (device_no >= MAX_DEVICES || p == NULL) return -1;
    if (io_flag > 1) return -52;
    if (terminal_user(device_no == 2u ? 1u : device_no)) return -1;
    ReservationEntry* entry = &mon_system()->reservations[device_no];
    if (io_flag == IO_FLAG_INPUT) {
        if (entry->reserved_input) return -1;
        entry->reserved_input = true;
        entry->input_session = NULL;
        entry->input_rt = p;
    } else {
        if (entry->reserved_output) return -1;
        entry->reserved_output = true;
        entry->output_session = NULL;
        entry->output_rt = p;
    }
    return 0;
}

const struct MonRtProgram* mon_device_rt_holder(uint32_t device_no, uint8_t io_flag) {
    if (device_no >= MAX_DEVICES || io_flag > 1) return NULL;
    const ReservationEntry* entry = &mon_system()->reservations[device_no];
    if (io_flag == IO_FLAG_INPUT) return entry->reserved_input ? entry->input_rt : NULL;
    return entry->reserved_output ? entry->output_rt : NULL;
}

int mon_release_device(uint32_t device_no, uint8_t io_flag) {
    if (device_no >= MAX_DEVICES) {
        return -1;
    }

    if (io_flag > 1) {
        mon_log(MON_LOG_WARN, "MON RELES: Invalid io_flag %u (must be 0 or 1)", io_flag);
        return -52;  /* Invalid parameter */
    }

    ReservationEntry* entry = &mon_system()->reservations[device_no];

    /* Per carved L07 BRELEASE (BRELE=010610B): releasing a valid device that is
     * not currently reserved is an idempotent SUCCESS no-op (the primitive
     * branches on DF.RESLI=0 straight to the register-restore/return with NO
     * error code loaded). Signal "not reserved" distinctly (-2) so the caller
     * can succeed on it, while a genuinely invalid device (-1) / bad io_flag
     * (-52) still errors. */
    if (io_flag == IO_FLAG_INPUT) {
        if (!entry->reserved_input) {
            mon_log(MON_LOG_DEBUG, "MON RELES: Device %u input not reserved (no-op)", device_no);
            return -2;
        }
        if (entry->input_session != mon_session()) return -1;   /* another session has it */
        entry->reserved_input = false;
        entry->input_session = NULL;
    } else {
        if (!entry->reserved_output) {
            mon_log(MON_LOG_DEBUG, "MON RELES: Device %u output not reserved (no-op)", device_no);
            return -2;
        }
        if (entry->output_session != mon_session()) return -1;   /* another session has it */
        entry->reserved_output = false;
        entry->output_session = NULL;
    }

    mon_log(MON_LOG_DEBUG, "MON RELES: Released device %u (%s)",
              device_no, io_flag == IO_FLAG_INPUT ? "input" : "output");
    return 0;
}

MonSession* mon_device_holder(uint32_t device_no, uint8_t io_flag)
{
    MonSession* user = terminal_user(device_no == 2u ? 1u : device_no);
    if (user != NULL)
    {
        return user;
    }
    if (device_no >= MAX_DEVICES || io_flag > 1u)
    {
        return NULL;
    }
    const ReservationEntry* entry = &mon_system()->reservations[device_no];
    if (io_flag == IO_FLAG_INPUT)
    {
        return entry->reserved_input ? entry->input_session : NULL;
    }
    return entry->reserved_output ? entry->output_session : NULL;
}

bool mon_is_device_reserved(uint32_t device_no, uint8_t io_flag) {
    if (device_no >= MAX_DEVICES) {
        return false;
    }

    ReservationEntry* entry = &mon_system()->reservations[device_no];
    return io_flag == IO_FLAG_INPUT ? entry->reserved_input : entry->reserved_output;
}

/* ============================================================
 * Open File API (MON 50/43)
 * ============================================================ */

/* The number the ND-500 table has entry e under (only for an open file an ND-500 program opened), else 0. */
static int nd500_table_number(const OpenFileEntry* e, int slot_number) {
    if (!e->in_use || !e->nd500_opened) return 0;
    return e->nd500_number != 0 ? (int)e->nd500_number : slot_number;
}

/* The slot number of the open file the ND-500 table has under n, or 0 (FCONV 101110 looks in FOPTA 173456). */
static int nd500_table_find(int n) {
    for (int i = 0; i < FILE_TABLE_SIZE; i++) {
        if (nd500_table_number(&mon_session()->open_files[i], FILE_NUMBER_MIN + i) == n) return FILE_NUMBER_MIN + i;
    }
    return 0;
}

int mon_file_number_nd500(int n) {
    if (n < FILE_NUMBER_MIN || n > FILE_NUMBER_MAX) return n;
    const int slot = nd500_table_find(n);
    if (slot != 0) return slot;
    const OpenFileEntry* e = &mon_session()->open_files[n - FILE_NUMBER_MIN];
    /* Slot n holds a file the program knows by another number: the ND-500 side has no file n. A file in slot n that
     * no ND-500 50B opened (a command opened it) comes back as n: whether an ND-500 program can reach such a file by
     * its ND-100 number was not measured (BUGS.md M241). */
    if (e->in_use && e->nd500_opened) return MON_FILE_NUMBER_NONE;
    return n;
}

int mon_file_number_resolve(int n) {
    if (n < 2 || n > 63) return n;
    for (int i = 0; i < FILE_TABLE_SIZE; i++) {
        const OpenFileEntry* e = &mon_session()->open_files[i];
        if (e->in_use && e->nd500_number == (uint32_t)n) return FILE_NUMBER_MIN + i;
    }
    return n;
}

bool mon_file_table_is_valid_file_number(int file_number) {
    file_number = mon_file_number_resolve(file_number);
    return file_number >= FILE_NUMBER_MIN && file_number <= FILE_NUMBER_MAX;
}

OpenFileEntry* mon_file_table_get(int file_number) {
    file_number = mon_file_number_resolve(file_number);
    if (!mon_file_table_is_valid_file_number(file_number)) {
        return NULL;
    }
    int index = file_number - FILE_NUMBER_MIN;
    return &mon_session()->open_files[index];
}

/* Global scratch file counter for unique naming */

/* ------------------------------------------------------------------
 * SINTRAN abbreviated file-name matching.
 *
 * Carved from L-VSX-500 segment 006-S3FS: comparator COMPS @041552,
 * scanner decision GOBJI @056326 (terminal codes at 056576-056607).
 * See CARVE-ANSWER-FLPAR-MDEAB-FOR-IMPLEMENTER.md at
 * NDInsight repository: tools/sintran-segment-carver/versions/
 *   L-VSX-500/re/segments-ref/006-S3FS/
 *
 * COMPS compares a whole supplied name against a whole stored name in
 * one pass; the '-' handling yields per-subpart behaviour implicitly.
 * On the guest side both strings end with 047 ('); by the time a name
 * reaches here the descriptor reader has already converted that to a
 * C NUL, so NUL is the terminator below.
 * ------------------------------------------------------------------ */
#define SINTRAN_NO_MATCH     0
#define SINTRAN_PREFIX_MATCH 1
#define SINTRAN_EXACT_MATCH  2

/* The last folder separator of a host path, or NULL. The path translation writes '\'
 * between the parts on Windows ('.\GUEST\H06DATA.DATA'), so there both '/' and '\'
 * end a folder name; elsewhere only '/'. */
static const char* host_last_separator(const char* path) {
    const char* slash = strrchr(path, '/');
#ifdef _WIN32
    const char* backslash = strrchr(path, '\\');
    if (backslash && (!slash || backslash > slash)) slash = backslash;
#endif
    return slash;
}

static int sintran_comps(const char* a, const char* b) {
    int i = 0, j = 0;
    for (;;) {
        char ca = a[i], cb = b[j];
        if (ca == cb) {
            if (ca == '\0') return SINTRAN_EXACT_MATCH;   /* 041603/041612 */
            i++; j++; continue;                           /* 041606 */
        }
        if (ca == '*') { i++; j++; continue; }            /* 041600/041661 */
        if (ca == '\0') return SINTRAN_PREFIX_MATCH;      /* 041616-041620 */
        if (ca == '-') {                                  /* 041621-041706 */
            /* Positional/empty subpart: skip B to its next '-' boundary.
             * UNVERIFIED (per carve doc): the exact branch when B's
             * terminator arrives before a '-' - i.e. the supplied name has
             * MORE subparts than the stored one - was not traced. Treated
             * as a mismatch here; the verified common path is unaffected. */
            while (b[j] != '-' && b[j] != '\0') j++;
            if (b[j] == '\0') return SINTRAN_NO_MATCH;
            i++; j++;
            continue;
        }
        return SINTRAN_NO_MATCH;                          /* 041621->041623->041614 */
    }
}

int mon_sintran_comps(const char* given, const char* stored) {
    return sintran_comps(given, stored);
}

/* Scanner decision (GOBJI @056326): exact wins outright; otherwise count
 * prefix matches - 0 -> 056 no-such, >1 -> 057 ambiguous, 1 -> unique.
 * Returns 0 and fills resolved[] on a unique/exact hit; else -46 (no such
 * file) or -47 (ambiguous). host_path is a literal path that already failed
 * to open; its directory is scanned for an abbreviation match. */
static int sintran_resolve_abbrev(const char* host_path, char* resolved, size_t resolved_size) {
    char dir[256];
    const char* base;
    const char* slash = host_last_separator(host_path);
    if (slash) {
        size_t dlen = (size_t)(slash - host_path);
        if (dlen >= sizeof(dir)) return -46;
        memcpy(dir, host_path, dlen);
        dir[dlen] = '\0';
        base = slash + 1;
    } else {
        strcpy(dir, ".");
        base = host_path;
    }

    /* Split the supplied basename into name and type; they are matched as
     * separate strings (the guest's NAME:TYPE framing is split off before
     * name matching - SEPOB @056645 / SEPFS @042622). */
    char want_name[128], want_type[32];
    const char* dot = strrchr(base, '.');
    if (dot) {
        size_t nlen = (size_t)(dot - base);
        if (nlen >= sizeof(want_name)) return -46;
        memcpy(want_name, base, nlen);
        want_name[nlen] = '\0';
        /* A type longer than the buffer is no type of any file here: no file, never a cut
         * name that could match a shorter one. */
        if (strlen(dot + 1) >= sizeof(want_type)) return -46;
        memcpy(want_type, dot + 1, strlen(dot + 1) + 1u);
    } else {
        snprintf(want_name, sizeof(want_name), "%s", base);
        want_type[0] = '\0';
    }

    MonHostName* hn = NULL;
    size_t hn_n = 0, hi;
    if (mon_hf_names(dir, &hn, &hn_n) != 0) return -46;

    int matches = 0;
    /* The directory (under 256 bytes, above), '/', and a directory entry (at most 255). */
    char found[sizeof(dir) + 1u + 256u];
    found[0] = '\0';
    for (hi = 0; hi < hn_n; hi++) {
        const char* const dname = hn[hi];
        if (dname[0] == '.') continue;
        /* NAME.TYPE.xat (and .xat.bad, .xat.tmp) is the side file of NAME.TYPE, never a
         * SINTRAN file: split at the last dot it would be a file NAME.TYPE of type xat and
         * make an abbreviation ambiguous (mon_xat.h). */
        if (mon_xat_is_side_file(dname)) continue;

        char have_name[128], have_type[32];
        const char* hdot = strrchr(dname, '.');
        if (hdot) {
            size_t nlen = (size_t)(hdot - dname);
            if (nlen >= sizeof(have_name)) continue;
            memcpy(have_name, dname, nlen);
            have_name[nlen] = '\0';
            /* A host file whose name or type does not fit is skipped, not cut: a cut type
             * matched a wanted type it was not. */
            if (strlen(hdot + 1) >= sizeof(have_type)) continue;
            memcpy(have_type, hdot + 1, strlen(hdot + 1) + 1u);
        } else {
            if (strlen(dname) >= sizeof(have_name)) continue;
            memcpy(have_name, dname, strlen(dname) + 1u);
            have_type[0] = '\0';
        }

        int nres = sintran_comps(want_name, have_name);
        if (nres == SINTRAN_NO_MATCH) continue;
        int tres = sintran_comps(want_type, have_type);
        if (tres == SINTRAN_NO_MATCH) continue;

        snprintf(found, sizeof(found), "%s/%s", dir, dname);
        if (nres == SINTRAN_EXACT_MATCH && tres == SINTRAN_EXACT_MATCH) {
            matches = 1;
            break;                       /* exact wins outright, scan stops */
        }
        matches++;                       /* 056535 MIN ,B41 */
    }
    mon_hf_names_free(hn);

    if (matches == 0) return -46;        /* 056 No such file name */
    if (matches > 1) return -47;         /* 057 Ambiguous file name */
    snprintf(resolved, resolved_size, "%s", found);
    return 0;
}

/* Public wrapper: given a literal host path <dir>/<NAME>.<TYPE> that does not
 * exist verbatim, scan its directory for a SINTRAN abbreviated-name match using
 * the carved COMPS/GOBJI rules. Returns 0 and fills resolved[] on a unique hit,
 * -46 (no such file) if nothing matched, -47 (ambiguous) if more than one did. */
int mon_resolve_abbrev(const char* host_path, char* resolved, size_t resolved_size) {
    return sintran_resolve_abbrev(host_path, resolved, resolved_size);
}

/* ------------------------------------------------------------------
 * Delete a file: the one routine of 54B DeleteFile and of DELETE-FILE through 70B
 * CallCommand (mon_file_table.h). What SINTRAN III did is in nd-lang tests/moncall M70
 * cases 13 to 28 (lane 2, SINTRAN III VSX/500 L on nd100x, ND-500 and ND-100 the same).
 * ------------------------------------------------------------------ */

static int host_name_type(const char* host_path, char* out, size_t size);
static int object_index_at_create(const char* host_path, char* why, size_t why_max);

/* Sets why and gives the "stop the program by name" answer of mon_file_delete and
 * mon_file_indexes (MON_FILE_DELETE_STOP == MON_FILE_INDEXES_STOP). */
static int delete_stop(char* why, size_t why_max, const char* text) {
    if (why && why_max) snprintf(why, why_max, "%s", text);
    return MON_FILE_DELETE_STOP;
}

/* 1 when the file at host_path is open in any session. */
static int file_is_open(const char* host_path) {
    return share_of_path(host_path) != NULL;
}

/* An existing file named by spec, looked up the way DELETE-FILE does (nd-lang tests/moncall
 * M70, lane 2): the name checked part by part, the user named or the one logged in, the name as
 * given else the one abbreviation that fits, in that user's folder. 0 with the host path in
 * path_out, the logged-in user in me_upper and the parsed name in fn; a SINTRAN error number;
 * or MON_FILE_DELETE_STOP with why set. other_user_error: the answer for a file of another user
 * named in spec, given before the lookup (070B for DELETE-FILE); 0 looks the file up there.
 * default_type: the type of a name given without one; NULL gives 056B then (DELETE-FILE). */
static int find_existing(const char* spec, int other_user_error, const char* default_type,
                         bool system_lookup, SintranFileName* fn,
                         char* me_upper, char* path_out, size_t path_max, char* why,
                         size_t why_max) {
    const char* me = mon_config_get_current_user();
    char text[160];
    char sintran[128];
    char host_path[512];
    char resolved[512];
    size_t k;
    int r;

    if (why && why_max) why[0] = '\0';
    r = mon_check_sintran_name_dir(spec, fn, why, why_max);
    if (r == MON_NAME_NOT_MEASURED) return MON_FILE_DELETE_STOP;
    if (r) return r; /* 021B ILLEGAL CHARACTER IN PARAMETER, cases 27 and 28 */
    /* "(DIR:USER)": the directory and the user, whole or short, found as SINTRAN III finds them
     * (mon_name_owner): 026B, 027B, 045B, 046B or 047B; fn->user and fn->dir the whole names after */
    r = mon_name_owner(fn, why, why_max);
    if (r < 0) return MON_FILE_DELETE_STOP;
    if (r) return r;

    /* The user: the one named, else the one logged in. Either must be in the root's user
     * list (mon_config_get_user_index); a named user that is not gives 047B (case 23). */
    if (!me || !me[0]) return delete_stop(why, why_max, "no logged-in user is set");
    for (k = 0; me[k] && k < SINTRAN_MAX_USER; k++)
        me_upper[k] = (char)toupper((unsigned char)me[k]);
    me_upper[k] = '\0';
    if (!mon_config_get_user_index(me_upper, NULL, NULL)) {
        snprintf(text, sizeof text, "the logged-in user %s is not in the user list of the "
                 "SINTRAN root", me_upper);
        return delete_stop(why, why_max, text);
    }
    if (!fn->dir[0] && fn->user[0] && !mon_config_get_user_index(fn->user, NULL, NULL))
        return MON_ERR_NO_SUCH_USER_MAIN;
    /* Another user's file: other_user_error before the lookup, except for a user with no pages reserved, whose
     * missing file was 073B also in DELETE-FILE ((RT)X:DATA as SYSTEM, where (RONNY)TEST:SYMB gave 070B; nd-lang
     * docs/measurements/short-names-lane2-2026-12-19.md section 5): that user's file is looked up first. */
    int other_after = 0;
    if (other_user_error && fn->user[0] && strcmp(fn->user, me_upper) != 0) {
        if (fn->dir[0] || !mon_config_user_has_no_pages(fn->user)) return other_user_error;
        other_after = 1;
    }

    /* No type: 056B for DELETE-FILE, though M70-LB:DATA was there (case 20; the manual: "The
     * type must be specified (no default type)"); the caller's default type otherwise. */
    if (!fn->type[0]) {
        if (!default_type) return MON_ERR_NO_SUCH_FILE_NAME;
        snprintf(fn->type, sizeof fn->type, "%s", default_type);
    }

    /* The host file: the name as given, else the one abbreviation that fits (cases 18, 21),
     * in the user's own folder. The name check above lets no '.', '/' or '\' through, so
     * the path stays in that folder. */
    if (fn->dir[0])
        snprintf(sintran, sizeof sintran, "(%s:%s)%s", fn->dir, fn->user[0] ? fn->user : me_upper, fn->name);
    else
        snprintf(sintran, sizeof sintran, "(%s)%s", fn->user[0] ? fn->user : me_upper, fn->name);
    if (mon_translate_path(sintran, fn->type, host_path, sizeof host_path) != 0)
        return delete_stop(why, why_max, "the file name does not fit a host path");
    if (!mon_hf_exists(host_path)) {
        r = sintran_resolve_abbrev(host_path, resolved, sizeof resolved);
        if (r == -47) return MON_ERR_AMBIGUOUS_FILE_NAME;
        if (r != 0) {
            /* SINTRAN looks in SYSTEM after the own user for a name without a user (50B,
             * GFILI). Whether DELETE-FILE does was not measured: stop when SYSTEM has it. */
            char sys_spec[64], sys_path[512], sys_found[512];
            if (!fn->user[0] && strcmp(me_upper, "SYSTEM") != 0) {
                snprintf(sys_spec, sizeof sys_spec, "(SYSTEM)%s", fn->name);
                if (mon_translate_path(sys_spec, fn->type, sys_path, sizeof sys_path) == 0 &&
                    (mon_hf_exists(sys_path) ||
                     sintran_resolve_abbrev(sys_path, sys_found, sizeof sys_found) != -46)) {
                    /* MON 50B's lookup (GFILI @057173B: the own user, then SYSTEM, mon_path.c): a
                     * caller that opens with 50B takes SYSTEM's file. LOAD-BINARY on lane 2: BPUN-FILES
                     * loaded and started (SYSTEM)PED-ENG-J (nd-lang app lane run bp53). SYSTEM's own
                     * abbreviations were not measured: only the whole name is taken. */
                    if (system_lookup && mon_hf_exists(sys_path)) {
                        snprintf(fn->user, sizeof fn->user, "%s", "SYSTEM");
                        snprintf(host_path, sizeof host_path, "%s", sys_path);
                        if (strlen(host_path) + 1 > path_max)
                            return delete_stop(why, why_max, "the host path does not fit");
                        memcpy(path_out, host_path, strlen(host_path) + 1);
                        return 0;
                    }
                    return delete_stop(why, why_max, "the name is not in the own user but "
                                       "fits a file of SYSTEM (not measured)");
                }
            }
            /* A user with no pages reserved: NO SPACE IN DEFAULT DIRECTORIES (073B), not 056B, for a file
             * that is not there; FLOPPY-USER and RT on lane 2 in COPY-FILE (both names), DELETE-FILE and
             * LIST-FILES, 056B again after GIVE-USER-SPACE (nd-lang
             * docs/measurements/short-names-lane2-2026-12-19.md section 5, BUGS M170). A user with no pages
             * that has a file was not measured. */
            if (!fn->dir[0] && mon_config_user_has_no_pages(fn->user[0] ? fn->user : me_upper))
                return MON_ERR_NO_SPACE_DEFAULT_DIR;
            return MON_ERR_NO_SUCH_FILE_NAME; /* case 15 */
        }
        snprintf(host_path, sizeof host_path, "%s", resolved);
    }
    if (other_after) return other_user_error; /* the file is there: as for any other user (not measured) */
    /* The host keeps one version of a file: ;1 is it (case 26), ;2 gives 074B (case 25). */
    if (fn->version > 1u) return MON_ERR_NO_SUCH_FILE_VERSION;
    if (strlen(host_path) >= path_max)
        return delete_stop(why, why_max, "the host path of the file is too long");
    memcpy(path_out, host_path, strlen(host_path) + 1);
    return 0;
}

int mon_file_host_path(const char* spec, const char* default_type, char* path, size_t path_max,
                       char* why, size_t why_max) {
    SintranFileName fn;
    char me_upper[SINTRAN_MAX_USER + 1];
    return find_existing(spec, MON_ERR_NOT_DIRECTORY_ACCESS, default_type, false, &fn, me_upper, path,
                         path_max, why, why_max);
}

static int host_path_read(const char* spec, const char* default_type, bool system_lookup, int open_code,
                          char* path, size_t path_max, char* why, size_t why_max);

int mon_file_host_path_read(const char* spec, const char* default_type, char* path, size_t path_max,
                            char* why, size_t why_max) {
    return host_path_read(spec, default_type, false, -1, path, path_max, why, why_max);
}

int mon_file_host_path_read_lookup(const char* spec, const char* default_type, char* path, size_t path_max,
                                   char* why, size_t why_max) {
    return host_path_read(spec, default_type, true, -1, path, path_max, why, why_max);
}

int mon_file_host_path_open_lookup(const char* spec, const char* default_type, unsigned access_code, char* path,
                                   size_t path_max, char* why, size_t why_max) {
    return host_path_read(spec, default_type, true, (int)access_code, path, path_max, why, why_max);
}

/* open_code < 0: another user's file without R answers 070B (the older form, kept for its callers); otherwise the
 * refusal MON 50B gives for that access code (mon_rights_open_error), as LOAD-BINARY's open with access 1 gave
 * NOT READ ACCESS on lane 2 (MON lane low boot 19, 2026-12-25). */
static int host_path_read(const char* spec, const char* default_type, bool system_lookup, int open_code, char* path,
                          size_t path_max, char* why, size_t why_max) {
    SintranFileName fn;
    char me_upper[SINTRAN_MAX_USER + 1];
    char owner[64];
    char rwhy[1200];
    unsigned word, tier;
    const int r = find_existing(spec, 0, default_type, system_lookup, &fn, me_upper, path, path_max, why, why_max);
    if (r) return r;
    if (!fn.user[0] || strcmp(fn.user, me_upper) == 0) return 0;
    /* Another user's file: its access word decides, as for SET-FILE-ACCESS above. */
    if (mon_rights_of_file(path, &word, owner, sizeof owner, rwhy, sizeof rwhy) != 0 ||
        mon_rights_for_user(path, me_upper, &tier, rwhy, sizeof rwhy) != 0)
        return delete_stop(why, why_max, rwhy);
    if (open_code >= 0) {
        const int e = mon_rights_open_error((unsigned)open_code, tier, -1);
        if (e == MON_RIGHTS_NOT_MEASURED) return delete_stop(why, why_max, "this open of another user's file");
        return e;
    }
    return (tier & MON_RIGHT_R) ? 0 : MON_ERR_NOT_DIRECTORY_ACCESS;
}

/* A new, empty host file that only the user of this process can read, from the moment it is
 * made. 0, or an errno (EEXIST: it is there). */
#ifdef _WIN32
/* The access list of the file: this user and nobody else, nothing taken over from the folder. */
static int host_create_private(const char* path) {
    BYTE user[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    BYTE acl[sizeof(ACL) + sizeof(ACCESS_ALLOWED_ACE) + SECURITY_MAX_SID_SIZE];
    SECURITY_DESCRIPTOR sd;
    SECURITY_ATTRIBUTES sa;
    HANDLE token;
    DWORD n = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return EACCES;
    const BOOL have = GetTokenInformation(token, TokenUser, user, sizeof user, &n);
    CloseHandle(token);
    if (!have || !InitializeAcl((PACL)acl, sizeof acl, ACL_REVISION) ||
        !AddAccessAllowedAce((PACL)acl, ACL_REVISION, FILE_ALL_ACCESS, ((TOKEN_USER*)user)->User.Sid) ||
        !InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION) ||
        !SetSecurityDescriptorDacl(&sd, TRUE, (PACL)acl, FALSE) ||
        !SetSecurityDescriptorControl(&sd, SE_DACL_PROTECTED, SE_DACL_PROTECTED))
        return EACCES;
    sa.nLength = sizeof sa;
    sa.lpSecurityDescriptor = &sd;
    sa.bInheritHandle = FALSE;
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, &sa, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD e = GetLastError();
        return e == ERROR_FILE_EXISTS || e == ERROR_ALREADY_EXISTS ? EEXIST
               : e == ERROR_PATH_NOT_FOUND || e == ERROR_FILE_NOT_FOUND ? ENOENT : EACCES;
    }
    CloseHandle(h);
    return 0;
}
#else
static int host_create_private(const char* path) {
    const int fd = open(path, O_CREAT | O_EXCL | O_WRONLY, 0600);
    if (fd < 0) return errno;
    close(fd);
    return 0;
}
#endif

int mon_file_create_private(const char* user, const char* name, const char* type, char* path,
                            size_t path_max, char* why, size_t why_max) {
    char spec[96];
    char rwhy[1200];
    int host;
    snprintf(spec, sizeof spec, "(%s)%s", user, name);
    if (mon_translate_path(spec, type, path, path_max) != 0) {
        snprintf(why, why_max, "the name does not fit a host path");
        return MON_FILE_CREATE_STOP;
    }
    /* the user's folder is made here, with the file: making the path made it up to 2026-12-24 (BUGS.md M206) */
    if (mon_hf_make_parent_dir(path) != 0) {
        snprintf(why, why_max, "the folder of user %s could not be made", user);
        return MON_FILE_CREATE_STOP;
    }
    host = host_create_private(path);
    int oir = 0;
    if (host != 0) {
        if (host == EEXIST) return MON_FILE_CREATE_EXISTS;
        snprintf(why, why_max, "the host file could not be made in the folder of user %s (errno %d)",
                 user, host);
        return MON_FILE_CREATE_STOP;
    }
    if (mon_rights_new_file(path, user, rwhy, sizeof rwhy) != 0 ||
        mon_rights_set(path, MON_RIGHTS_WORD(0, 0, 0x1F), rwhy, sizeof rwhy) != 0 ||
        file_dates_new(path, rwhy, sizeof rwhy) != 0 ||
        (oir = object_index_at_create(path, rwhy, sizeof rwhy)) != 0) {
        mon_hf_remove(path);
        (void)mon_xat_remove(path);
        snprintf(why, why_max, "%.180s", rwhy);
        return oir == MON_FILE_CREATE_TOO_MANY ? MON_FILE_CREATE_TOO_MANY : MON_FILE_CREATE_STOP;
    }
    return 0;
}

/* A new folder that only the user of this process can use, from the moment it is made (the
 * dump folders). 0, or an errno (EEXIST: it is there). */
#ifdef _WIN32
/* The access list: this user and nobody else, given on to what is made inside, nothing taken
 * over from the folder above. */
static int host_mkdir_private(const char* path) {
    BYTE user[sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE];
    BYTE acl[sizeof(ACL) + sizeof(ACCESS_ALLOWED_ACE) + SECURITY_MAX_SID_SIZE];
    SECURITY_DESCRIPTOR sd;
    SECURITY_ATTRIBUTES sa;
    HANDLE token;
    DWORD n = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return EACCES;
    const BOOL have = GetTokenInformation(token, TokenUser, user, sizeof user, &n);
    CloseHandle(token);
    if (!have || !InitializeAcl((PACL)acl, sizeof acl, ACL_REVISION) ||
        !AddAccessAllowedAceEx((PACL)acl, ACL_REVISION, OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE,
                               FILE_ALL_ACCESS, ((TOKEN_USER*)user)->User.Sid) ||
        !InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION) ||
        !SetSecurityDescriptorDacl(&sd, TRUE, (PACL)acl, FALSE) ||
        !SetSecurityDescriptorControl(&sd, SE_DACL_PROTECTED, SE_DACL_PROTECTED))
        return EACCES;
    sa.nLength = sizeof sa;
    sa.lpSecurityDescriptor = &sd;
    sa.bInheritHandle = FALSE;
    if (CreateDirectoryA(path, &sa)) return 0;
    const DWORD e = GetLastError();
    return e == ERROR_ALREADY_EXISTS ? EEXIST : e == ERROR_PATH_NOT_FOUND ? ENOENT : EACCES;
}
#else
static int host_mkdir_private(const char* path) {
    return mkdir(path, 0700) == 0 ? 0 : errno;
}
#endif

/* A folder that is there already counts when it is a folder. 0 or an errno. */
static int dump_folder_make(const char* path) {
    struct stat st;
    const int e = host_mkdir_private(path);
    if (e == 0) return 0;
    if (e == EEXIST && stat(path, &st) == 0 && S_ISDIR(st.st_mode)) return 0;
    return e == EEXIST ? ENOTDIR : e;
}

int mon_dump_host_folder(const char* user, bool make, char* path, size_t path_max, char* why,
                         size_t why_max) {
    const char* root = mon_config_get_sintran_root();
    size_t len = root ? strlen(root) : 0;
    int n, e;
    while (len > 1 && (root[len - 1] == '/' || root[len - 1] == '\\')) len--;
    if (!len) {
        snprintf(why, why_max, "no SINTRAN root is set");
        return -1;
    }
    for (const char* c = user; *c; c++) {
        if (!(isupper((unsigned char)*c) || isdigit((unsigned char)*c) || *c == '-')) {
            snprintf(why, why_max, "the user name %.40s does not fit a host folder", user);
            return -1;
        }
    }
    n = snprintf(path, path_max, "%.*s-DUMPS", (int)len, root);
    if (n < 0 || (size_t)n >= path_max) {
        snprintf(why, why_max, "the dump folder's name is too long for the host");
        return -1;
    }
    if (make && (e = dump_folder_make(path)) != 0) {
        snprintf(why, why_max, "the dump folder beside the SINTRAN root could not be made (errno %d)", e);
        return -1;
    }
    n = snprintf(path, path_max, "%.*s-DUMPS/%s", (int)len, root, user);
    if (n < 0 || (size_t)n >= path_max || !user[0]) {
        snprintf(why, why_max, "the dump folder's name is too long for the host");
        return -1;
    }
    if (make && (e = dump_folder_make(path)) != 0) {
        snprintf(why, why_max, "the dump folder of user %s could not be made (errno %d)", user, e);
        return -1;
    }
    return 0;
}

int mon_dump_host_create(const char* folder, const char* name, char* path, size_t path_max,
                         char* why, size_t why_max) {
    const int n = snprintf(path, path_max, "%s/%s.DUMP", folder, name);
    int host;
    if (n < 0 || (size_t)n >= path_max) {
        snprintf(why, why_max, "the name does not fit a host path");
        return MON_FILE_CREATE_STOP;
    }
    host = host_create_private(path);
    if (host == EEXIST) return MON_FILE_CREATE_EXISTS;
    if (host != 0) {
        snprintf(why, why_max, "the dump file could not be made in the dump folder (errno %d)", host);
        return MON_FILE_CREATE_STOP;
    }
    return 0;
}

int mon_dump_host_list(const char* folder, char (*names)[20], size_t max, size_t* count) {
    MonHostName* hn = NULL;
    size_t hn_n = 0, hi;
    int r;
    *count = 0;
    r = mon_hf_names(folder, &hn, &hn_n);
    if (r == 1) return 0; /* no folder yet: no dumps */
    if (r != 0) return -1;
    for (hi = 0; hi < hn_n && *count < max; hi++) {
        const char* const dname = hn[hi];
        const size_t n = strlen(dname);
        if (n < 6 || n - 5u >= sizeof names[0] || strcmp(dname + n - 5u, ".DUMP") != 0) continue;
        memcpy(names[*count], dname, n - 5u);
        names[*count][n - 5u] = '\0';
        (*count)++;
    }
    mon_hf_names_free(hn);
    return 0;
}

/* The first first_n and the last last_n bytes of an open host file: 1 when the file holds both. */
static int host_ends(MonHostFile* f, uint8_t* first, size_t first_n, uint8_t* last, size_t last_n) {
    uint64_t size = 0;
    if (mon_hf_size(f, &size) != 0 || size < (uint64_t)last_n) return 0;
    return mon_hf_pread(f, 0, first, first_n) == (long)first_n &&
           mon_hf_pread(f, size - last_n, last, last_n) == (long)last_n;
}

int mon_dump_host_ends(const char* path, uint8_t* first, size_t first_n, uint8_t* last,
                       size_t last_n, int64_t* mtime) {
    MonHostStat st;
    MonHostFile* f = hf_open(path, "rb");
    int ok;
    if (!f) return -1;
    ok = mon_hf_stat(path, &st) == 0 && st.exists && host_ends(f, first, first_n, last, last_n);
    mon_hf_close(f);
    if (ok) *mtime = st.mtime;
    return ok ? 0 : -1;
}

int mon_dump_host_delete(const char* path) {
    return mon_hf_remove(path) == 0 ? 0 : -1;
}

int mon_file_host_append(const char* path, size_t at, const uint8_t* p, size_t n, char* why,
                         size_t why_max) {
    MonHostFile* f = hf_open(path, "r+b"); /* never made again when somebody deleted it */
    uint64_t size = 0;
    int ok = f && mon_hf_size(f, &size) == 0 && size == (uint64_t)at &&
             (n == 0 || mon_hf_pwrite(f, size, p, n) == (long)n);
    if (f && mon_hf_close(f) != 0) ok = 0;
    if (!ok) snprintf(why, why_max, "the file could not be written (deleted meanwhile, or the disk is full)");
    return ok ? 0 : -1;
}

int mon_file_host_written(const char* path) {
    char why[1200];
    return mon_xat_host_kept(path, why, sizeof why);
}

int mon_file_host_ends(const char* user, const char* name, const char* type, uint8_t* first,
                       size_t first_n, uint8_t* last, size_t last_n, int64_t* mtime, char* path,
                       size_t path_max) {
    char spec[96];
    MonHostFile* f;
    int ok;
    snprintf(spec, sizeof spec, "(%s)%s", user, name);
    if (mon_translate_path(spec, type, path, path_max) != 0) return -1;
    f = hf_open(path, "rb");
    if (!f) return -1;
    ok = host_ends(f, first, first_n, last, last_n);
    mon_hf_close(f);
    return ok && mon_xat_host_mtime(path, mtime) == 0 ? 0 : -1;
}

int mon_file_host_load(const char* path, size_t max, uint8_t** p, size_t* n) {
    MonHostFile* f = hf_open(path, "rb");
    uint64_t size = 0;
    *p = NULL;
    *n = 0;
    if (!f) return -1;
    if (mon_hf_size(f, &size) != 0 || size > (uint64_t)max) {
        mon_hf_close(f);
        return -1;
    }
    *p = (uint8_t*)malloc(size ? (size_t)size : 1u);
    if (*p) {
        const long r = size ? mon_hf_pread(f, 0, *p, (size_t)size) : 0;
        *n = r > 0 ? (size_t)r : 0u;
    }
    mon_hf_close(f);
    if (*p && *n == (size_t)size) return 0;
    free(*p);
    *p = NULL;
    return -1;
}

int mon_file_delete(const char* spec, char* why, size_t why_max) {
    SintranFileName fn;
    char me_upper[SINTRAN_MAX_USER + 1];
    char text[160];
    char found[512];
    const char* path = found;
    /* Another user's file: 070B, also for SYSTEM (case 22, measured as LANE2 and as SYSTEM;
     * friend access was not measured and is not modelled). That this comes before the
     * file is looked up is an inference: the measured file was there. */
    int r = find_existing(spec, MON_ERR_NOT_DIRECTORY_ACCESS, NULL, false, &fn, me_upper, found,
                          sizeof found, why, why_max);
    if (r) return r;
    /* The own file without D access in the own tier: 070B, and the file stays (DELETE-FILE and
     * 54B both, as LANE2 after SET-FILE-ACCESS ...,R,R,RWA; nd-lang
     * docs/measurements/moncall-54b-nd100-2026-12-09.md). An open file: 105B, and the file
     * stays (DELETE-FILE of a file connected as 102, 54B of a file opened by 50B; same
     * document). A file both open and without D was not measured: which answer comes first
     * is not known, so it stops by name. */
    {
        unsigned tier = 0;
        char rwhy[300];
        if (mon_rights_for_user(path, me_upper, &tier, rwhy, sizeof rwhy) != 0)
            return delete_stop(why, why_max, rwhy);
        if (!(tier & MON_RIGHT_D) && file_is_open(path))
            return delete_stop(why, why_max, "the file is open and the user has no D access to "
                               "it (which error comes first was not measured)");
        if (!(tier & MON_RIGHT_D)) return MON_ERR_NOT_DIRECTORY_ACCESS;
        if (file_is_open(path)) return MON_ERR_FILE_ALREADY_OPEN;
    }
    if (mon_hf_remove(path) != 0) {
        snprintf(text, sizeof text, "the host could not delete the file (errno %d)", errno);
        return delete_stop(why, why_max, text);
    }
    mon_log(MON_LOG_DEBUG, "DELETE: '%s' -> %s deleted", spec, path);
    /* Its pages go back to the owner, read from the side file before that goes. */
    if (mon_file_release_pages(path, text, sizeof text) != 0) return delete_stop(why, why_max, text);
    /* The side file NAME.TYPE.xat goes with the file, as RetroIO's XatSidecar.Delete does. */
    if (mon_xat_remove(path) != 0)
        return delete_stop(why, why_max, "the file is deleted, but its side file .xat could "
                           "not be deleted");
    /* The deleted file's object index is free again (mon_config_forget_object_index). */
    {
        char name_type[64];
        if (host_name_type(path, name_type, sizeof name_type) &&
            !mon_config_forget_object_index(fn.user[0] ? fn.user : me_upper, name_type))
            return delete_stop(why, why_max, "the file is deleted, but its object index could "
                               "not be taken out of " MON_CONFIG_USER_FILE);
    }
    return 0;
}

/* An empty old name: AMBIGUOUS FILE NAME with several :DATA files of the user; with one or none it
 * was not measured. */
static int rename_empty_name(char* why, size_t why_max) {
    MonFileListEntry* list = malloc(sizeof *list * 4096u);
    size_t count = 0, k;
    char me[SINTRAN_MAX_USER + 1];
    const char* user = mon_config_get_current_user();
    int r;
    if (!list) return delete_stop(why, why_max, "no memory");
    for (k = 0; user && user[k] && k < SINTRAN_MAX_USER; k++) me[k] = (char)toupper((unsigned char)user[k]);
    me[k] = '\0';
    r = mon_file_list(me, "", "DATA", list, 4096u, &count, why, why_max);
    free(list);
    if (r) return r;
    if (count < 2u)
        return delete_stop(why, why_max, "RENAME-FILE with an empty old name and not several :DATA files");
    return MON_ERR_AMBIGUOUS_FILE_NAME;
}

int mon_file_rename(const char* spec, const char* new_name, const char* new_type, char* why,
                    size_t why_max) {
    SintranFileName fn;
    char me_upper[SINTRAN_MAX_USER + 1];
    char found[512], to[512], full[64], xat[520], to_xat[520], was[64], is[64], text[160];
    char old_name[SINTRAN_MAX_NAME + 1];
    const char* dot;
    size_t n;
    int r;
    if (spec[0] == '\0') return rename_empty_name(why, why_max);
    /* A file of another user is looked up first: 232B from SYSTEM of (UTILITY)R7A:DATA gave 056B with no such
     * file and 070B (NOT DIRECTORY ACCESS) with the file there (nd-lang probe MB7C on lane 2,
     * docs/measurements/monb7-2026-12-14.md section 3); SSY-SERVER-A05's rename of (ND-OPERATIONS)SSY-SYSF-A04:DATA,
     * not there, gave 056B on lane 2 (docs/measurements/monb11-2026-12-14.md section 2). Neither the user nor the
     * way in changes it: run by SYSTEM and by LANE2, 232B and RENAME-FILE at the @ prompt alike gave NO SUCH FILE
     * NAME for (UTILITY)NOSUCH:DATA and (SYSTEM)NOSUCH:DATA, and NOT DIRECTORY ACCESS for (UTILITY)R7A:DATA there
     * (nd-lang probe MBC1, docs/measurements/monb12-2026-12-14.md section 1). */
    r = find_existing(spec, 0, "DATA", false, &fn, me_upper, found, sizeof found, why, why_max);
    if (r) return r;
    if (fn.user[0] && strcmp(fn.user, me_upper) != 0) return MON_ERR_NOT_DIRECTORY_ACCESS;
    if (!host_name_type(found, was, sizeof was))
        return delete_stop(why, why_max, "the file's host name does not fit");
    if (new_name[0] == '\0' && new_type[0] == '\0') return 0;   /* an empty answer: nothing printed */
    dot = strchr(was, ':');
    n = (size_t)(dot - was);
    if (n >= sizeof old_name) return delete_stop(why, why_max, "the file's name is too long");
    memcpy(old_name, was, n);
    old_name[n] = '\0';
    if (new_type[0] == '\0') {
        if (strcmp(dot + 1, "DATA") != 0)
            return delete_stop(why, why_max, "RENAME-FILE of a file not :DATA to a name with no type "
                               "was not measured");
        new_type = "DATA";
    }
    if (new_name[0] == '\0') new_name = old_name;       /* ":SYMB" */
    snprintf(full, sizeof full, "(%s)%s", me_upper, new_name);
    if (mon_translate_path(full, new_type, to, sizeof to) != 0)
        return delete_stop(why, why_max, "the new file name does not fit a host path");
    if (snprintf(is, sizeof is, "%s:%s", new_name, new_type) >= (int)sizeof is)
        return delete_stop(why, why_max, "the new file name is too long");
    /* its own name too; a host that keeps another case of the name has one file of it */
    if (strcmp(was, is) == 0 || mon_hf_exists(to)) return MON_ERR_FILE_ALREADY_EXISTS;
    if (file_is_open(found)) return MON_ERR_FILE_ALREADY_OPEN;
    if (mon_xat_path(found, xat, sizeof xat) != 0 || mon_xat_path(to, to_xat, sizeof to_xat) != 0)
        return delete_stop(why, why_max, "the path of the side file does not fit");
    if (mon_hf_exists(to_xat))
        return delete_stop(why, why_max, "a side file .xat of the new name is there with no file");
    if (mon_hf_rename(found, to) != 0) {
        snprintf(text, sizeof text, "the host could not rename the file (errno %d)", errno);
        return delete_stop(why, why_max, text);
    }
    if (mon_hf_exists(xat) && mon_hf_rename(xat, to_xat) != 0) {
        (void)mon_hf_rename(to, found);
        return delete_stop(why, why_max, "the host could not rename the side file .xat");
    }
    /* the object index stays the file's (ABCDEF:DATA, index 0, renamed XX:DATA: index 0) */
    if (!mon_config_rename_object_index(me_upper, was, is))
        return delete_stop(why, why_max, "the file is renamed, but its object index could not be "
                           "moved in " MON_CONFIG_USER_FILE);
    mon_log(MON_LOG_DEBUG, "RENAME: '%s' -> %s", spec, to);
    return 0;
}

int mon_file_set_access(const char *spec, unsigned word, unsigned keep_mask, MonSetAccessDoor door,
                        char *why, size_t why_max)
{
    SintranFileName fn;
    char me_upper[SINTRAN_MAX_USER + 1];
    char found[512];
    char owner[64];
    char rwhy[1200];
    unsigned old_word;
    /* A file of another user is looked up and its access word decides (below). A name with no
     * type is NAME:SYMB (the manual, page 447: "The default file type is :SYMB"; not
     * measured). */
    int r = find_existing(spec, 0, "SYMB", false, &fn, me_upper, found, sizeof found, why, why_max);
    if (r) return r; /* 056B: NOSUCHR:DATA (nd-lang probe G50R case 9) */
    if (mon_rights_of_file(found, &old_word, owner, sizeof owner, rwhy, sizeof rwhy) != 0)
        return delete_stop(why, why_max, rwhy);
    /* The owner may change the access with or without D in the own tier: own R, then RWA,
     * then RWACD, all normal returns (G50R cases 1, 7, 8). */
    /* Another user, SYSTEM included, needs D in the tier that applies to it (lane 2, SINTRAN III VSX/500 L,
     * 2026-12-23, SET-FILE-ACCESS at the @ prompt read back with FILE-STATISTICS: LANE3 on LANE2's file with
     * public RWACD set R,R,R and it was kept; LANE3 and SYSTEM on LANE2's file with public NONE, friend RWACD:
     * NOT DIRECTORY ACCESS, the file unchanged). The manual's "User SYSTEM and RT may set the access protection
     * for any files" (@SET-FILE-ACCESS rule 1) did not hold for SYSTEM there. The Ada installer INSTALL-ADA-A00,
     * as SYSTEM, set (ADA-COMMON)X-COM-SCRATCH--X:0123 through 237B and took the skip (nd-lang application
     * lane, 2026-12-23); that file's access word was not read, so whether SYSTEM's tier there held D is not
     * known. LANE2 on (SYSTEM)MON-CALL-NAMES-A:DATA, public R: 070B (G50S case 20). */
    /* SYSTEM on another user's file depends on the door (lane 2, 2026-12-23):
     * - 237B: SINTRAN took it whatever SYSTEM's tier: MONGA row n on (RONNY)TEST:SYMB, public NONE, RONNY with no
     *   friends, the skip (nd-lang docs/measurements/moncall-334b-237b-nd100-2026-12-10.md); INSTALL-ADA-A00 on
     *   (ADA-COMMON)X-COM-SCRATCH--X:0123, public R, ADA-COMMON with no friends, the skip, and the file then held
     *   RWACD on all three (application lane, the debugger at 052544B, ndtool on the pack). So it goes on as for
     *   the owner.
     * - the command: SYSTEM, not LANE2's friend, on LANE2's SFX1:DATA (public NONE): NOT DIRECTORY ACCESS, the
     *   file unchanged (commands SFX1). A public tier that is not NONE was not measured for SYSTEM there and stops
     *   by name. */
    const bool other = strcasecmp(owner, me_upper) != 0;
    if (other && strcmp(me_upper, "SYSTEM") == 0)
    {
        if (door == MON_SET_ACCESS_MONITOR_CALL)
        {
            word = (old_word & keep_mask) | (word & ~keep_mask);
            if (mon_rights_set(found, word, rwhy, sizeof rwhy) != 0)
                return delete_stop(why, why_max, rwhy);
            mon_log(MON_LOG_DEBUG, "SetFileAccess by SYSTEM: '%s' -> %s word %06o", spec, found,
                    word);
            return 0;
        }
        unsigned tier;
        if (mon_rights_for_user(found, me_upper, &tier, rwhy, sizeof rwhy) != 0)
            return delete_stop(why, why_max, rwhy);
        if (tier == 0)
            return MON_ERR_NOT_DIRECTORY_ACCESS;
        return delete_stop(
            why, why_max,
            "SET-FILE-ACCESS by SYSTEM on another user's file whose tier for SYSTEM is not "
            "NONE was not measured");
    }
    if (strcasecmp(owner, me_upper) != 0)
    {
        unsigned tier;
        if (mon_rights_for_user(found, me_upper, &tier, rwhy, sizeof rwhy) != 0)
            return delete_stop(why, why_max, rwhy);
        if (!(tier & MON_RIGHT_D))
            return MON_ERR_NOT_DIRECTORY_ACCESS;
    }
    word = (old_word & keep_mask) | (word & ~keep_mask);
    if (mon_rights_set(found, word, rwhy, sizeof rwhy) != 0) return delete_stop(why, why_max, rwhy);
    mon_log(MON_LOG_DEBUG, "SET-FILE-ACCESS: '%s' -> %s word %06o", spec, found, word);
    return 0;
}

/* The file type word (object entry bytes 28-29) of a host file: the side file's ndfs.file_type_flags
 * when it is there. Without it: 0 for a file that holds no page, FILETYPE_INDEXED for one that does.
 * On lane 2 an empty file made with CREATE-FILE NAME,0 showed no type in FILE-STATISTICS (0 pages)
 * and took SET-TEMPORARY-FILE, while WRIT:DATA, written with 7 bytes, showed (INDEXED FILE) with 1
 * page and gave 103B (nd-lang docs/measurements/set-temporary-file-lane2-2026-12-13.md). The pages
 * are mon_file_host_pages' (its side file's count, else its bytes rounded up). 0, or -1 with why set. */
static int file_type_word(const char* host_path, uint32_t* word, char* why, size_t why_max) {
    uint32_t flags = 0, pages = 0;
    int r = mon_xat_get_u32(host_path, MON_XAT_FILE_TYPE_FLAGS_KEY, &flags, why, why_max);
    if (r < 0) return -1;
    if (r == 1) {
        *word = flags;
        return 0;
    }
    if (mon_file_host_pages(host_path, &pages, why, why_max) != 0) return -1;
    *word = pages != 0u ? (uint32_t)FILETYPE_INDEXED : 0u;
    return 0;
}

/* The checks of SET-TEMPORARY-FILE before the mark (S3FS 120246B-120373B): 0 with the host path in found and
 * the type word in *word when the file can be marked, else the answer (a SINTRAN error number or
 * MON_FILE_DELETE_STOP with why set). */
static int temporary_check(const char* spec, char* found, size_t found_max, uint32_t* word, char* why,
                           size_t why_max) {
    SintranFileName fn;
    char me_upper[SINTRAN_MAX_USER + 1];
    char text[1200];
    /* The name is looked up as DELETE-FILE does it (find_existing); a name with no type is NAME:SYMB
     * (lane 2, STF2: SET-TEMPORARY-FILE TS marked TS:SYMB; TD with only TD:DATA there gave 056B),
     * not :DATA as the manual says. (NOUSER)X:DATA gave 047B and T#D:DATA 021B. */
    int r = find_existing(spec, 0, "SYMB", false, &fn, me_upper, found, found_max, why, why_max);
    if (r) return r;
    /* Another user's file (S3FS GFIAC, its answer with bit 4 gives 070B at 120356B) was not
     * measured. */
    if (fn.user[0] && strcmp(fn.user, me_upper) != 0)
        return delete_stop(why, why_max, "SET-TEMPORARY-FILE of another user's file was not measured");
    if (file_is_open(found))
        return delete_stop(why, why_max, "SET-TEMPORARY-FILE of a file that is open was not measured");
    if (file_type_word(found, word, text, sizeof text) != 0) return delete_stop(why, why_max, text);
    /* S3FS 120366B-120373B: the type word shifted left 4 not 0 (any of bits 0-11) gives 103B.
     * Lane 2: a file made temporary before, a contiguous file, an indexed file with a page. */
    if (*word & 07777u) return MON_ERR_FILE_TYPE_DEFINED;
    return 0;
}

int mon_file_find_for_temporary(const char* spec, char* why, size_t why_max) {
    char found[512];
    uint32_t word = 0;
    return temporary_check(spec, found, sizeof found, &word, why, why_max);
}

/* SET-TEMPORARY-FILE of a name in quotes, a new file: the body's GCFIL (L07 064670B) makes the file, then the
 * mark as for one that is there. Lane 2 through 70B (nd-lang probe MPAE, round22-lane2-2026-12-13.md
 * section 2): "(SYSTEM)TEMP-FILE-MPAE:TEMP" made the file with 0 pages and the indexed bit; a name in quotes
 * of a file that is there gave FILE ALREADY EXISTS (MON_FILE_CREATE_EXISTS here). Not measured, stop by name:
 * a name with no type, a version, another user. */
int mon_file_set_temporary_new(const char* spec, char* why, size_t why_max) {
    SintranFileName fn;
    char path[1024];
    char text[1200];
    const char* me = mon_config_get_current_user();
    int r = mon_check_sintran_name(spec, &fn, why, why_max);
    if (r == MON_NAME_NOT_MEASURED) return MON_FILE_DELETE_STOP;
    if (r) return delete_stop(why, why_max, "SET-TEMPORARY-FILE of a new file with a character the name check "
                                            "refuses: not measured");
    if (!fn.type[0]) return delete_stop(why, why_max, "SET-TEMPORARY-FILE of a new file with no type: not measured");
    if (fn.version) return delete_stop(why, why_max, "SET-TEMPORARY-FILE of a new file with a version: not measured");
    if (!me || !me[0]) return delete_stop(why, why_max, "no logged-in user is set");
    if (fn.user[0] && strcasecmp(fn.user, me) != 0)   /* fn.user is in capitals; me as configured */
        return delete_stop(why, why_max, "SET-TEMPORARY-FILE of a new file of another user: not measured");
    if (mon_translate_path(fn.name, fn.type, path, sizeof path) != 0)
        return delete_stop(why, why_max, "SET-TEMPORARY-FILE: a file name that cannot be placed in a folder here");
    r = mon_file_create_pages(path, false, 0u, text, sizeof text);
    if (r == MON_FILE_CREATE_EXISTS) return r;
    if (r != 0) return delete_stop(why, why_max, text);
    return mon_file_set_temporary(spec, why, why_max);
}

int mon_file_set_temporary(const char* spec, char* why, size_t why_max) {
    char found[512];
    char text[1200];
    uint32_t word = 0;
    const int r = temporary_check(spec, found, sizeof found, &word, why, why_max);
    if (r) return r;
    /* S3FS 120376B-120401B: word OR bit 8 OR bit 3; FILE-STATISTICS then showed (INDEXED FILE)
     * (TEMPORARY FILE). */
    word |= (uint32_t)(FILETYPE_TEMPORARY | FILETYPE_INDEXED);
    if (mon_xat_set_number(found, MON_XAT_FILE_TYPE_FLAGS_KEY, (long)word, text, sizeof text) != 0)
        return delete_stop(why, why_max, text);
    mon_log(MON_LOG_DEBUG, "SET-TEMPORARY-FILE: '%s' -> %s type word %06o", spec, found, (unsigned)word);
    return 0;
}

/* "NAME:TYPE" in capitals from a host path ".../NAME.TYPE" (the last '.' of the last
 * part). 0 when the path has no such last part or it does not fit. */
static int host_name_type(const char* host_path, char* out, size_t size) {
    const char* base = host_path;
    const char* dot = NULL;
    size_t i;
    for (const char* p = host_path; *p; p++) {
        if (*p == '/' || *p == '\\') base = p + 1;
    }
    for (const char* p = base; *p; p++) {
        if (*p == '.') dot = p;
    }
    if (!dot || dot == base || !dot[1] || strlen(base) >= size) return 0;
    for (i = 0; base[i]; i++) {
        out[i] = (&base[i] == dot) ? ':' : (char)toupper((unsigned char)base[i]);
    }
    out[i] = '\0';
    return 1;
}

static int name_type_order(const void* a, const void* b) {
    return strcmp((const char*)a, (const char*)b);
}

/* Every file in the user's folder dir that has no object index yet (put there by the host,
 * not made through ndmonlib) gets one now, in name order, so the numbers do not hang on the
 * order the host lists a folder in. skip (a NAME:TYPE, or NULL) is left out: the file being
 * made, which gets its number after them. 0, or -1 when USERS.JSON could not be written. */
/* The object indexes a user holds in USERS.JSON, read in one reading of the file
 * (mon_config_object_index_table) and kept sorted by NAME:TYPE in capitals. Asking USERS.JSON once
 * per file (mon_config_get_object_index reads the whole file each time) made 215B take about 65 ms a
 * call in a folder of 622 files (nd-lang lane C, UE-RENAME-A01; docs/measurements/monb11-2026-12-14.md
 * section 3). */
typedef struct IndexEntry {
    char key[100];
    unsigned index;
} IndexEntry;

typedef struct IndexTable {
    IndexEntry* e;
    size_t n, cap;
    int failed;
} IndexTable;

static void index_table_add(void* arg, const char* name_type, unsigned object_index) {
    IndexTable* t = arg;
    size_t k;
    if (t->failed) return;
    if (t->n == t->cap) {
        size_t cap = t->cap ? t->cap * 2u : 64u;
        IndexEntry* more = realloc(t->e, sizeof *more * cap);
        if (!more) { t->failed = 1; return; }
        t->e = more;
        t->cap = cap;
    }
    for (k = 0; name_type[k] && k + 1u < sizeof t->e[t->n].key; k++)
        t->e[t->n].key[k] = (char)toupper((unsigned char)name_type[k]);
    t->e[t->n].key[k] = '\0';
    t->e[t->n].index = object_index;
    t->n++;
}

static int index_entry_order(const void* a, const void* b) {
    return strcmp(((const IndexEntry*)a)->key, ((const IndexEntry*)b)->key);
}

/* 1 with the table filled and sorted; 0 when USERS.JSON or the user's list is not good, or no memory */
static int index_table_load(const char* owner, IndexTable* t) {
    memset(t, 0, sizeof *t);
    if (!mon_config_object_index_table(owner, index_table_add, t) || t->failed) {
        free(t->e);
        memset(t, 0, sizeof *t);
        return 0;
    }
    if (t->n > 1u) qsort(t->e, t->n, sizeof t->e[0], index_entry_order);
    return 1;
}

/* The index of NAME:TYPE (any case) in the table, or NULL when it has none */
static const IndexEntry* index_table_find(const IndexTable* t, const char* name_type) {
    IndexEntry want;
    size_t k;
    for (k = 0; name_type[k] && k + 1u < sizeof want.key; k++) want.key[k] = (char)toupper((unsigned char)name_type[k]);
    want.key[k] = '\0';
    return t->n ? bsearch(&want, t->e, t->n, sizeof t->e[0], index_entry_order) : NULL;
}

static int number_unnumbered_files(const char* owner, const char* dir, const char* skip) {
    typedef char NameType[100];
    NameType* names;
    size_t n = 0, cap = 64, i;
    MonHostName* hn = NULL;
    size_t hn_n = 0, hi;
    int ok = 1;
    IndexTable held;
    if (mon_hf_names(dir, &hn, &hn_n) != 0) return 0;
    names = malloc(sizeof *names * cap);
    if (!names) { mon_hf_names_free(hn); return -1; }
    for (hi = 0; hi < hn_n; hi++) {
        const char* const dname = hn[hi];
        if (dname[0] == '.' || mon_xat_is_side_file(dname)) continue;
        if (!strrchr(dname, '.')) continue; /* a host file with no type is no SINTRAN file */
        if (n == cap) {
            NameType* more = realloc(names, sizeof *names * cap * 2u);
            if (!more) { ok = 0; break; }
            names = more;
            cap *= 2u;
        }
        if (!host_name_type(dname, names[n], sizeof names[n])) continue;
        if (skip && strcmp(names[n], skip) == 0) continue;
        n++;
    }
    mon_hf_names_free(hn);
    qsort(names, n, sizeof names[0], name_type_order);
    /* Only the files with no number yet go to mon_config_get_object_index, which hands the number out
     * and writes it; the ones that have one are seen in one reading of USERS.JSON. When that reading
     * fails, every file is asked as before (mon_config_get_object_index then gives its own 0). */
    if (!index_table_load(owner, &held)) memset(&held, 0, sizeof held);
    for (i = 0; ok && i < n; i++) {
        unsigned di, ui, oi;
        if (held.n && index_table_find(&held, names[i])) continue;
        if (!mon_config_get_object_index(owner, names[i], &di, &ui, &oi)) ok = 0;
    }
    free(held.e);
    free(names);
    return ok ? 0 : -1;
}

/* A file just made gets its FILE number (object index) at once: the lowest free number of its
 * user, 0 too and a number a delete freed (sintranx src/docs/measurements-command-class-and-
 * case.md section 4, lane 2: B, C, D made after A were 1, 2, 3; E after C was deleted got 2; K
 * after A was deleted got 0). Handing it out later, at the first listing, gave numbers in the
 * order the host lists the folder (sintranx BUGS S41 item 5). Files the host put in the folder
 * without a number get theirs first (number_unnumbered_files). A folder whose user is not in
 * USERS.JSON has no numbers to give (mon_file_list stops on such a user's files by name): 0
 * then, nothing written. 0, or -1 with why. */
static int object_index_at_create(const char* host_path, char* why, size_t why_max) {
    char owner[SINTRAN_MAX_USER + 1];
    char name_type[100];
    char dir[512];
    const char* sep;
    unsigned di, ui, oi;
    size_t k;
    if (mon_path_owner(host_path, owner, sizeof owner) == 0) return 0;
    for (k = 0; owner[k]; k++) owner[k] = (char)toupper((unsigned char)owner[k]);
    if (!mon_config_get_user_index(owner, NULL, NULL)) return 0;
    if (!host_name_type(host_path, name_type, sizeof name_type)) return 0;
    sep = host_last_separator(host_path);
    if (!sep || (size_t)(sep - host_path) >= sizeof dir) {
        snprintf(why, why_max, "CreateFile: the folder of %s does not fit", host_path);
        return -1;
    }
    memcpy(dir, host_path, (size_t)(sep - host_path));
    dir[sep - host_path] = '\0';
    if (number_unnumbered_files(owner, dir, name_type) != 0 ||
        !mon_config_get_object_index(owner, name_type, &di, &ui, &oi)) {
        snprintf(why, why_max, "CreateFile: no FILE number for (%s)%s: " MON_CONFIG_USER_FILE
                 " could not be read or written", owner, name_type);
        return -1;
    }
    /* The number must lie in one of the user's object blocks (256 entries each). Lowest free first, so a
     * number past them means every entry of every block is used: the file is not made (lane 2, the 257th
     * file of SYSTEM with one block: ATTEMPT TO CREATE TOO MANY FILES, nothing made). */
    {
        unsigned blocks = 0;
        if (!mon_config_get_object_blocks(owner, &blocks)) {
            snprintf(why, why_max, "CreateFile: (%s): its " MON_CONFIG_OBJECT_BLOCKS_KEY " in " MON_CONFIG_USER_FILE
                     " is not 1 to 16", owner);
            (void)mon_config_forget_object_index(owner, name_type);
            return -1;
        }
        if (oi >= blocks * MON_CONFIG_OBJECT_BLOCK_FILES) {
            (void)mon_config_forget_object_index(owner, name_type);
            snprintf(why, why_max, "CreateFile: every entry of the %u object block(s) of %s is used: 077B ATTEMPT TO "
                     "CREATE TOO MANY FILES, measured for the CREATE-FILE command only", blocks, owner);
            return MON_FILE_CREATE_TOO_MANY;
        }
    }
    return 0;
}

int mon_file_indexes(int file_number, unsigned* dir_index, unsigned* user_index,
                     unsigned* object_index, char* why, size_t why_max) {
    OpenFileEntry* e;
    char owner[SINTRAN_MAX_USER + 1];
    char name_type[64];

    if (why && why_max) why[0] = '\0';
    /* The answers SINTRAN III VSX/500 L gave to 217B for numbers that are not an open
     * file (nd-lang docs/measurements/moncall-217b-2026-11-30.md, probe G217): -1 127B;
     * 0 and a closed 101B 132B; 1 (the terminal), 77B and 200B 133B. That every negative
     * number gives 127B, every number 100B-177B not open 132B and every other number 133B
     * is an inference from those cases. */
    if (file_number < 0) return MON_ERR_FILE_NUMBER_RANGE;
    if (file_number == 0) return MON_ERR_FILE_NOT_OPEN;
    if (!mon_file_table_is_valid_file_number(file_number)) return MON_ERR_NOT_MASS_STORAGE;
    e = mon_file_table_get(file_number);
    if (!e || !e->in_use) return MON_ERR_FILE_NOT_OPEN;
    /* The terminal's scratch file (SCRATCH)SCRATCHnn:DATA is a file of the user SCRATCH like any other:
     * nd-lang probe MPAJ on lane 2 (round 23, docs/measurements/round23-lane2-2026-12-13.md) gave
     * directory 0, user 4 (SCRATCH's index on that pack), object 0 for SCRATCH01 on 100B. So its
     * indexes come from USERS.JSON as for any user's file. A scratch file made from a :TYPE name
     * (SCRATCH-nnnnn) was not measured and still stops by name. */
    if (e->is_scratch && !e->is_terminal_scratch)
        return delete_stop(why, why_max, "the file is a scratch file made from a :TYPE name (217B on "
                                         "one was not measured)");
    if (!mon_path_owner(e->host_path, owner, sizeof owner) ||
        !host_name_type(e->host_path, name_type, sizeof name_type))
        return delete_stop(why, why_max, "the open file's host path has no USER/NAME.TYPE form");
    if (!mon_config_get_object_index(owner, name_type, dir_index, user_index, object_index)) {
        if (why && why_max)
            snprintf(why, why_max, "user %s or its object indexes are not in a good "
                     MON_CONFIG_USER_FILE " of the SINTRAN root, or it could not be written",
                     owner);
        return MON_FILE_INDEXES_STOP;
    }
    return 0;
}

/* 274B GetFileIndexes by name (mon_file_table.h). */
int mon_file_indexes_of_name(const char* spec, unsigned* dir_index, unsigned* user_index,
                             unsigned* object_index, char* why, size_t why_max) {
    SintranFileName fn;
    char me_upper[SINTRAN_MAX_USER + 1];
    char found[512];
    char owner[SINTRAN_MAX_USER + 1];
    char name_type[100];
    /* With no type: 056B for FMAC-1408 when only FMAC-1408D:PROG was there (nd-lang probe MONWE row
     * i). Whether a NAME:SYMB would have been found (the manual's default type elsewhere) was not
     * measured: that case stops by name. */
    const int has_type = (strchr(spec, ':') != NULL);
    int r = find_existing(spec, 0, "SYMB", false, &fn, me_upper, found, sizeof found, why, why_max);
    if (r == MON_ERR_NO_SUCH_FILE_NAME || r == MON_FILE_DELETE_STOP) return r;
    if (r) return r;
    if (!has_type)
        return delete_stop(why, why_max, "GetFileIndexes (274B): a name with no type when a :SYMB "
                           "file of that name is there was not measured"); /* BUGS.md M105 */
    if (!mon_path_owner(found, owner, sizeof owner) || !host_name_type(found, name_type, sizeof name_type))
        return delete_stop(why, why_max, "GetFileIndexes (274B): the file's host path has no "
                           "USER/NAME.TYPE form");
    /* A whole NAME:TYPE of the logged-in user (MONWE row g), or a whole (USER)NAME:TYPE with the user's whole
     * name, another user's file too (nd-lang probe MFIX rows A and B, lane 2, as SYSTEM: (RONNY)TEST:SYMB gave
     * RONNY's indexes, (SYSTEM)FMAC-1408D:PROG the same as without the user). An abbreviation, a directory part
     * or a version still stops by name. */
    /* The main directory's whole name before the user, "(PACK-ONE:ADA-COMMON)X-COM-SCRATCH--X:0123'": INSTALL-ADA-A00
     * on lane 2 as SYSTEM took the skip with that user's indexes, as without the directory part (application lane,
     * 2026-12-23). A short directory name or another directory still stops by name. */
    const char* bare = spec;
    int user_named = 0;
    if (spec[0] == '(') {
        const char* close = strchr(spec, ')');
        const char *ustart = spec + 1;
        const char *colon = close ? memchr(spec + 1, ':', (size_t)(close - spec - 1)) : NULL;
        int dir_ok = 1;
        if (colon != NULL)
        {
            char dname[SINTRAN_MAX_USER + 1];
            const size_t dlen = (size_t)(colon - spec - 1);
            MonDirectoryInfo d;
            dir_ok = 0;
            if (dlen > 0u && dlen < sizeof dname)
            {
                memcpy(dname, spec + 1, dlen);
                dname[dlen] = '\0';
                dir_ok = mon_directory_find(dname, &d) == 0 && d.host_root[0] == '\0' &&
                         strcasecmp(d.name, dname) == 0;
            }
            ustart = colon + 1;
        }
        const size_t ulen = close ? (size_t)(close - ustart) : 0u;
        if (dir_ok && close != NULL && ulen > 0u && strchr(close, ':') != NULL &&
            ulen == strlen(owner) && strncasecmp(ustart, owner, ulen) == 0)
        {
            bare = close + 1;
            user_named = 1;
        }
    }
    if (strcasecmp(name_type, bare) != 0 || (!user_named && strcasecmp(owner, me_upper) != 0))
        return delete_stop(why, why_max, "GetFileIndexes (274B): an abbreviated name, another user's "
                           "file or a name with a user or a version was not measured"); /* BUGS.md M105 */
    if (!mon_config_get_object_index(owner, name_type, dir_index, user_index, object_index)) {
        if (why && why_max)
            snprintf(why, why_max, "user %s or its object indexes are not in a good "
                     MON_CONFIG_USER_FILE " of the SINTRAN root, or it could not be written", owner);
        return MON_FILE_INDEXES_STOP;
    }
    return 0;
}

/* Upshift in place (SINTRAN upshifts supplied file names; on-disk names are
 * already upper - do both so a lowercase pattern like ":dom" still matches). */
static void sintran_upshift(char* s) {
    for (; *s; s++) if (*s >= 'a' && *s <= 'z') *s -= 32;
}

/* Does host filename `host_base` (e.g. "LINKER.DOM") match the SINTRAN file-spec
 * pattern `pattern` (e.g. ":DOM", "LI:DOM", "LINK*", "LINKER") under the carved
 * COMPS rules? Pattern is split on ':' into NAME:TYPE, the host name on its last
 * '.'; an EMPTY name or type matches ANY (COMPS treats an exhausted supplied
 * string as a prefix match). NULL/empty pattern matches everything. Returns 1 on
 * match, 0 otherwise. This is the same comparator the scanner (GOBJI) applies. */
int mon_sintran_name_matches(const char* pattern, const char* host_base) {
    if (mon_xat_is_side_file(host_base)) return 0;  /* a side file is never a SINTRAN file */
    if (!pattern || !*pattern) return 1;

    char wname[128], wtype[32];
    const char* colon = strchr(pattern, ':');
    if (colon) {
        size_t nlen = (size_t)(colon - pattern);
        if (nlen >= sizeof(wname)) nlen = sizeof(wname) - 1;
        memcpy(wname, pattern, nlen); wname[nlen] = '\0';
        snprintf(wtype, sizeof(wtype), "%s", colon + 1);
    } else {
        snprintf(wname, sizeof(wname), "%s", pattern);
        wtype[0] = '\0';
    }

    char hname[128], htype[32];
    const char* dot = strrchr(host_base, '.');
    if (dot) {
        size_t nlen = (size_t)(dot - host_base);
        if (nlen >= sizeof(hname)) nlen = sizeof(hname) - 1;
        memcpy(hname, host_base, nlen); hname[nlen] = '\0';
        snprintf(htype, sizeof(htype), "%s", dot + 1);
    } else {
        snprintf(hname, sizeof(hname), "%s", host_base);
        htype[0] = '\0';
    }

    sintran_upshift(wname); sintran_upshift(wtype);
    sintran_upshift(hname); sintran_upshift(htype);

    if (sintran_comps(wname, hname) == SINTRAN_NO_MATCH) return 0;
    if (sintran_comps(wtype, htype) == SINTRAN_NO_MATCH) return 0;
    return 1;
}

/* TERMINAL, opened with 50B. SINTRAN III VSX/500 L gave a PLANC-500 program file number 1, its
 * own terminal, for TERMINAL with type SYMB and access 2, with access 0, with type DATA, for
 * (SYSTEM)TERMINAL and for TERM; 2B OutByte on that number wrote to the terminal (nd-lang probe
 * G5TM on lane 2, docs/measurements/moncall-50b-terminal-2026-12-01.md). FILE-COMPARE opens its
 * log file this way when the name TERMINAL is given. Opened a second time before a close it gave
 * file number 130B, a third time 131B, with the normal return (probe G5T2 on lane 2,
 * docs/measurements/moncall-50b-terminal-2026-12-01.md section 2): 263B on 130B answered as for
 * the terminal (type 1, DevAttr 5B), 2B on it wrote to the terminal (G5TM), and after 43B on 130B
 * the next open gave 130B again; access 0, 1 and 2 gave the same; a file opened meanwhile got
 * 101B. 43B -1 in between, and then an open, gave 1 again.
 *
 * The second and later opens take a slot of the open-file table marked is_terminal (no host
 * file), so a file opened meanwhile gets another number, as on lane 2. On such a number
 * (probe G5TN): 2B OutByte writes to the terminal, 45B GetTypeRing answers as for file 1
 * (114054B, status 3, SINTRAN file number 1), 120B WriteToFile gives 174B; after 43B on it 2B
 * gives 123B and 45B 002B (the slot is free). mon_file_terminal_device maps the number to
 * device 1 for the calls that were measured; every other call that looks the slot up through
 * MON_FILE_ACCESS_UNMEASURED stops by name. That the numbers are the lowest free slot from
 * 130B up is inference from 130B, 131B and 130B again after a close; what SINTRAN gives when
 * 130B is held by a file was not measured, so that stops by name (-101). Why the numbers
 * start at 130B is not known. */

#define TERMINAL_SECOND_FIRST 0130  /* the first number of a second TERMINAL open (G5T2) */

static int terminal_open(const char* name) {
    if (mon_session()->terminal_file_open) {
        /* The lowest free slot from 130B up. A slot from 130B up held by a file before the
         * first free one was not measured. */
        for (int no = TERMINAL_SECOND_FIRST; no <= FILE_NUMBER_MAX; no++) {
            OpenFileEntry* e = &mon_session()->open_files[no - FILE_NUMBER_MIN];
            if (e->in_use && !e->is_terminal) {
                mon_log(MON_LOG_WARN, "MON OPEN: '%s' again, file %o is held by a file -> -101",
                        name, (unsigned)no);
                return -101;
            }
            if (e->in_use) continue;
            memset(e, 0, sizeof(*e));
            e->in_use = true;
            e->is_terminal = true;
            e->access_mode = ACCESS_RAND_RDWR;  /* access 0, 1 and 2 gave the same (G5T2) */
            e->open_gen = mon_session()->file_generation;
            object_entry_init_terminal(&e->object_entry, "TERMINAL", 1);
            mon_log(MON_LOG_INFO, "MON OPEN: '%s' is the own terminal again, file number %o",
                    name, (unsigned)no);
            return no;
        }
        mon_log(MON_LOG_WARN, "MON OPEN: '%s' again, no free number from 130B -> -101", name);
        return -101;
    }
    mon_session()->terminal_file_open = true;
    mon_log(MON_LOG_INFO, "MON OPEN: '%s' is the own terminal, file number 1", name);
    return 1;
}

static void end_program(MonContext* ctx, const char* reason, bool close_files);

void mon_end_program(MonContext* ctx, const char* reason) {
    end_program(ctx, reason, true);
}

/* The caller ends because it started another program (70B or 317B from an ND-100 program). Its files stay open
 * while that program runs, and that program's own end closes them (BUGS M42; lane 2 boot 673, new-planc probes
 * M3EF and M3EG: the started program's 50B got 102B while the caller's file held 101B, its LIST-OPEN-FILES,, listed
 * both, and after its end only the scratch file 100B was open). */
void mon_end_program_started_another(MonContext* ctx, const char* reason) {
    end_program(ctx, reason, false);
}

static void end_program(MonContext* ctx, const char* reason, bool close_files) {
    /* TERMINAL-STATUS's LAST COMMAND: once a program started by name from @ has ended and the terminal is back at @,
     * it is empty, whether or not the program read input (nd-lang lane B, 2026-12-22, PGTPD and PECHB on lane 2). A
     * program started through 70B by another one ends here too and the other goes on; that was not measured, so the
     * line is kept then (caller_count). */
    MonSession *ended = mon_session();
    if (ended != NULL && ended->caller_count == 0u)
    {
        ended->last_command[0] = '\0';
        ended->last_command_answered = false;
    }
    if (close_files) mon_file_table_close_all_but_scratch(ctx);
    mon_request_halt(ctx, reason);
    ctx->program_ended = 1;
}

/* A user break (ESCAPE) in a monitor call ends the program. Its files are closed then, the scratch file
 * not: lane 2, ND-100 programs, nd-lang probe MPEH (OPEN T 3 as 101B, ESCAPE in 1B: USER BREAK AT 20B) and
 * UE-MEMAIN-C03 (OPEN T 3 of DDBTABLES-E:VTM, ESCAPE in 1B): LIST-OPEN-FILES at @ afterwards listed only the
 * scratch file (docs/measurements/215b-lane2-2026-12-17.md in nd-lang). Whether SINTRAN III closes them at
 * the break or on the way back to @ cannot be told from the terminal. An ND-500 program's break was not
 * measured: its files are left as before (BUGS.md M162). A break outside a monitor call is the front end's
 * (M162 too). */
void mon_end_program_user_break(MonContext* ctx) {
    if (ctx->caller_nd100) mon_file_table_close_all_but_scratch(ctx);
    mon_request_halt(ctx, "User break (ESCAPE)");
    ctx->user_break = 1;
    mon_mode_termination_user_break(); /* the background termination commands, when enabled (mon_mode.h) */
}

/* An ESCAPE taken from the terminal input inside a monitor call (MON_TIN_ESCAPE) with escape on: the user break.
 * With a user escape handler set by 300B the case is not measured for these calls, so it stops by name, the
 * call named in the text. Otherwise the break is noted (321B function 7 reads it) and the program ends as
 * mon_end_program_user_break does. One rule for 503B (lane 2, probe MPEH) and 50B with the name read from the
 * terminal (MON lane low boot 380, BUGS M243). Returns true when the program was ended by the break, false when
 * it was stopped by name. */
bool mon_escape_ends_program(MonContext* ctx, const char* call) {
    if (mon_get_user_escape_enabled(1)) {
        char why[160];
        snprintf(why, sizeof why, "%s: ESCAPE with a user escape handler (300B) on: not measured", call); /* BUGS.md M84 */
        mon_request_halt(ctx, why);
        return false;
    }
    mon_last_error_user_break();
    mon_end_program_user_break(ctx);   /* the program's files closed (lane 2, probe MPEH) */
    return true;
}

void mon_file_table_close_terminal(void) {
    mon_session()->terminal_file_open = false;
}

bool mon_name_is_terminal(const char* name) {
    return name && name[0] != '\0' && strncmp("TERMINAL", name, strlen(name)) == 0;
}

uint32_t mon_file_terminal_device(uint32_t file_no) {
    /* The number of the own terminal is the own terminal: from terminal 47B, 16B, 66B and 2B of 47B
     * answered as of 1 (nd-lang probe MONTN, lane 2; the other calls: inference). Not a number an ND-500
     * program gave a file. */
    if (file_no > 1u && file_no == mon_session()->terminal_no &&
        mon_file_number_resolve((int)file_no) == (int)file_no) return 1u;
    return mon_file_is_terminal_number(file_no) ? 1u : file_no;
}

bool mon_file_is_terminal_number(uint32_t file_no) {
    if (file_no > (uint32_t)FILE_NUMBER_MAX) return false;
    const OpenFileEntry* e = mon_file_table_get((int)file_no);
    return e && e->in_use && e->is_terminal;
}

/* The answer to opening a file that is open already, in this session or another: 0 = opened, and
 * *after is the new state; -78 = 116B File already opened for write by you; -54 = 105B File already
 * open; MON_OPEN_BY_OTHER 155B, MON_OPEN_WRITE_BY_OTHER 156B; -100 = not measured.
 *
 * Measured on lane 2 (SINTRAN III VSX/500 L; nd-lang docs/measurements/log-in-out-2026-12-02.md section
 * 4, sessions-2026-12-02.md section 6, probe MONLO, and moncall-50b-open-twice-2026-12-01.md):
 * - reads (1, 3, 7, 13B) share the file; 6 and 7 share it with reads and with 6;
 * - a write (every other code) wants the file for itself, and reads want it without a writer;
 * - the error is "by you" (105B, 116B) when the last open given was this terminal's, else 155B, 156B;
 *   the last opener stays when it has closed while the file is still open elsewhere;
 * - 6 makes the file COMMON till the last close: a read is refused then (116B, 156B);
 * - 6 and 7 are given beside the terminal's own write, and refused (156B) beside another's.
 * 12B as the one that has it open was not measured (M50 case 06 is 12B on a file open for write). */
static int share_answer(const MonOpenFile* o, const MonSession* me, uint8_t access,
                        MonShareState* after) {
    const bool by_me = o->last == me;
    *after = o->state;
    if (o->state == MON_SHARE_UNKNOWN) return -100;
    /* The terminal's own second open with 13B, and with 12B beside a read, were not measured. */
    if (by_me && (access == ACCESS_ND500_11 ||
                  (access == ACCESS_ND500_10 && o->state != MON_SHARE_WRITE))) return -100;
    switch (access) {
    case ACCESS_SEQ_READ:
    case ACCESS_RAND_READ:
    case ACCESS_ND500_11:
        if (o->state == MON_SHARE_READ) return 0;
        return by_me ? -78 : MON_OPEN_WRITE_BY_OTHER;
    case ACCESS_RAND_RDWR_CTG:
        if (o->state == MON_SHARE_READ) *after = MON_SHARE_COMMON;
        if (o->state == MON_SHARE_WRITE && !by_me) return MON_OPEN_WRITE_BY_OTHER;
        return 0;
    case ACCESS_RAND_READ_CTG:
        if (o->state == MON_SHARE_WRITE && !by_me) return MON_OPEN_WRITE_BY_OTHER;
        return 0;
    default:
        return by_me ? -54 : MON_OPEN_BY_OTHER;
    }
}

/* The state of a file after its first open with the code. */
static MonShareState share_first(uint8_t access) {
    switch (access) {
    case ACCESS_SEQ_READ:
    case ACCESS_RAND_READ:
    case ACCESS_RAND_READ_CTG:
    case ACCESS_ND500_11:
        return MON_SHARE_READ;
    case ACCESS_RAND_RDWR_CTG:
        return MON_SHARE_COMMON;
    case ACCESS_ND500_10:
        return MON_SHARE_UNKNOWN;
    default:
        return MON_SHARE_WRITE;
    }
}

static int file_open(const char* filename, const char* filetype, uint8_t access_mode,
                     int requested_file_no, bool nd500, bool owner_rights);

/* mon_file_open_why: what the last refused open of this thread failed on (set where it returns
 * MON_OPEN_NAME_REFUSED or MON_OPEN_SIDE_FILE_BAD). */
static _Thread_local char s_open_why[2700];

const char* mon_file_open_why(void) {
    return s_open_why;
}

int mon_file_open_ex(const char* filename, const char* filetype, uint8_t access_mode,
                     int requested_file_no) {
    return file_open(filename, filetype, access_mode, requested_file_no, false, false);
}

int mon_file_open_nd500(const char* filename, const char* filetype, uint8_t access_mode,
                        int requested_file_no) {
    return file_open(filename, filetype, access_mode, requested_file_no, true, false);
}

int mon_file_open_owner_rights(const char* filename, const char* filetype, uint8_t access_mode,
                               int requested_file_no, bool nd500) {
    return file_open(filename, filetype, access_mode, requested_file_no, nd500, true);
}

/* Whether the host file is a SINTRAN contiguous file, for the open check of access codes 6, 7 and
 * 8 (mon_rights_open_error): 1 contiguous, 0 indexed, -1 not known. Only the side file's
 * ndfs.file_type_flags says it for sure. With no flags and no page count the file layer opens the
 * file as indexed (object_entry_init_file). With no flags and a page count it is not known: a
 * contiguous file made with pages has one (mon_file_create_pages), and so has an indexed file
 * whose pages were stored (mon_file_store_pages). */
static int file_contiguous(const char* host_path) {
    char why[256];
    uint32_t flags = 0, pages = 0;
    int r = mon_xat_get_u32(host_path, MON_XAT_FILE_TYPE_FLAGS_KEY, &flags, why, sizeof why);
    if (r < 0) return -1;
    if (r == 1) {
        if (flags & FILETYPE_CONTIGUOUS) return 1;
        if (flags & FILETYPE_INDEXED) return 0;
        return -1;
    }
    r = mon_xat_get_u32(host_path, MON_XAT_PAGES_IN_FILE_KEY, &pages, why, sizeof why);
    if (r == 0) return 0;
    return -1;
}

static int file_open(const char* filename, const char* filetype, uint8_t access_mode,
                     int requested_file_no, bool nd500, bool owner_rights) {
    s_open_why[0] = '\0';
    int free_slot = -1;
    bool is_scratch = false;
    char scratch_name[64] = {0};
    const char* effective_filename = filename;
    const char* effective_filetype = filetype;

    /* SINTRAN "create-on-open" convention: a file name enclosed in double quotes
     * means "create this file if it does not already exist" (it becomes an indexed
     * file); WITHOUT quotes the file must already exist. Primary sources:
     * ND-60.050.06 SINTRAN III Users Guide p1422 ("A file may be created ... by
     * the @OPEN-FILE ... command ... with the file name surrounded by quotation
     * marks"), and ND-60.128.5 SINTRAN III Reference Manual ("If the file does not
     * exist, it is created by giving the name in quotes. It will be an indexed
     * file.").
     *
     * The quotes arrive as literal characters in the name (the ND linker passes
     * FileName='"A-TEST"' for `OPEN-DOMAIN "A-TEST"`). Strip them so the real file
     * name is used; the create itself is handled by the write-mode fallback below.
     * quoted_create records that this open explicitly asked to create. */
    char unquoted_name[128];
    bool quoted_create = false;
    if (filename) {
        size_t nlen = mon_strlen_sintran(filename);
        if (nlen >= 2 && filename[0] == '"' && filename[nlen - 1] == '"') {
            size_t inner = nlen - 2;
            if (inner < sizeof(unquoted_name)) {
                memcpy(unquoted_name, filename + 1, inner);
                unquoted_name[inner] = '\0';
                effective_filename = unquoted_name;
                quoted_create = true;
                mon_log(MON_LOG_DEBUG, "MON OPEN: quoted name '%s' -> create '%s'",
                        filename, unquoted_name);
            }
        }
    }


    /* Handle :TYPE scratch file syntax
     *
     * When filename is just ":TYPE" (e.g., ":NRF"), it means "create a
     * scratch file of type TYPE". Generate unique name like SCRATCH-00001.
     */
    if (filename && filename[0] == ':') {
        is_scratch = true;

        /* Use part after colon as the file type if not empty */
        const char* type_part = filename + 1;
        size_t type_len = mon_strlen_sintran(type_part);
        if (type_len > 0 && (!filetype || filetype[0] == '\0' ||
            (uint8_t)filetype[0] == SINTRAN_STRING_END)) {
            effective_filetype = type_part;
        }

        /* Generate unique scratch filename */
        snprintf(scratch_name, sizeof(scratch_name), "(SCRATCH)SCRATCH-%05d",
                 mon_session()->scratch_counter++);
        effective_filename = scratch_name;

        mon_log(MON_LOG_INFO, "MON OPEN: Generating scratch file '%s:%s' for '%s'",
                scratch_name, effective_filetype ? effective_filetype : "",
                filename);
    }

    /* If caller requested a specific file number, try to use it */
    /* A number 2 to 77B from an ND-500 program: SINTRAN III opened the file and gave that number
     * back, and the program used it for the file (nd-lang probe G50G on lane 2: 5, 12B; with a
     * name that is not there 56B, so the name is looked up first, probe G50F). The file gets a
     * free slot as for 0 and keeps the number in nd500_number. A number some open file already
     * has: 54B, as for 100B-177B in use (inference, not measured). 1 is the terminal and is
     * kept as before. */
    uint32_t nd500_number = 0;
    if (requested_file_no >= 2 && requested_file_no <= 63) {
        if (mon_file_number_resolve(requested_file_no) != requested_file_no) {
            mon_log(MON_LOG_WARN, "MON OPEN: Requested file number %d already in use",
                    requested_file_no);
            return -54;
        }
        nd500_number = (uint32_t)requested_file_no;
        requested_file_no = 0;
    }
    /* 100B-177B from an ND-500 program: the ND-100 open (MON 50, 103027) takes the lowest free slot, and the
     * program gets the number it asked for (S3SM5 103047-103050: n not 0 jumps past the search), when the ND-500
     * table does not have it already (FCONV 101110: error 130B there; 54B here as for 2-77B, BUGS.md M241). */
    if (nd500 && requested_file_no >= FILE_NUMBER_MIN && requested_file_no <= FILE_NUMBER_MAX) {
        if (nd500_table_find(requested_file_no) != 0) {
            mon_log(MON_LOG_WARN, "MON OPEN: the ND-500 file number %o is in use", requested_file_no);
            return -54;
        }
        nd500_number = (uint32_t)requested_file_no;
        requested_file_no = 0;
    }
    if (requested_file_no != 0) {
        if (!mon_file_table_is_valid_file_number(requested_file_no)) {
            mon_log(MON_LOG_WARN, "MON OPEN: Requested file number %d out of range (64-127)",
                    requested_file_no);
            return -52;  /* Error 52: Invalid parameter */
        }

        int requested_slot = requested_file_no - FILE_NUMBER_MIN;
        if (mon_session()->open_files[requested_slot].in_use) {
            mon_log(MON_LOG_WARN, "MON OPEN: Requested file number %d already in use",
                    requested_file_no);
            return -54;  /* Error 54: File already open */
        }
        free_slot = requested_slot;
    } else {
        /* Find a free slot */
        for (int i = 0; i < FILE_TABLE_SIZE; i++) {
            if (!mon_session()->open_files[i].in_use) {
                free_slot = i;
                break;
            }
        }
    }

    if (free_slot < 0) {
        mon_log(MON_LOG_WARN, "MON OPEN: No free file slots");
        return -55;  /* Error 55: No free file slots */
    }

    OpenFileEntry* entry = &mon_session()->open_files[free_slot];
    int file_number = FILE_NUMBER_MIN + free_slot;

    /* An ND-500 open's number in the ND-500 table (S3SM5 103046-103120). Asked for: that number (above). 0: the
     * ND-100 number m when the ND-500 table does not have it, else the lowest number from 130B to 177B the table
     * does not have (103055-103070); none: a path not measured (103071-103103). */
    if (nd500 && nd500_number == 0) {
        if (nd500_table_find(file_number) != 0) {
            for (int k = 0130; k <= FILE_NUMBER_MAX && nd500_number == 0; k++) {
                if (nd500_table_find(k) == 0) nd500_number = (uint32_t)k;
            }
            if (nd500_number == 0) {
                mon_log(MON_LOG_WARN, "MON OPEN: no ND-500 file number 130B-177B free");
                return MON_OPEN_ND500_NUMBERS_FULL;
            }
        }
    }
    if (nd500_number == (uint32_t)file_number) nd500_number = 0;

    /* Parse SINTRAN name to extract user, name, and extension */
    char parsed_user[32] = {0};
    char parsed_name[32] = {0};
    char parsed_ext[16] = {0};
    mon_parse_sintran_name(effective_filename, parsed_user, sizeof(parsed_user),
                           parsed_name, sizeof(parsed_name),
                           parsed_ext, sizeof(parsed_ext));

    /* Check if this is a scratch file (user is "SCRATCH" or detected from :TYPE syntax) */
    if (!is_scratch) {
        is_scratch = (strcasecmp(parsed_user, "SCRATCH") == 0);
    }

    /* An empty name (the terminator alone, no user named): 057B Ambiguous file name under
     * SINTRAN III VSX/500 L on lane 2, with access 0 and 1, for a default type many files have,
     * one file has and no file has (nd-lang probe MONSA cases 02, 03, 04, 06). So the empty name
     * is refused before the type is looked at; where SINTRAN's name scan (SEPOB/GOBJI, 006-S3FS)
     * does it was not carved. A user with an empty name and an empty name in quotes were not
     * measured and are not taken here. GPM-2365B opens its output file with the name typed,
     * empty when the line was empty, and prints SINTRAN's text for the answer. */
    if (filename && !is_scratch && !quoted_create && parsed_user[0] == '\0' && parsed_name[0] == '\0') {
        mon_log(MON_LOG_WARN, "MON OPEN: empty name -> 057B Ambiguous file name");
        return -47;
    }

    /* TERMINAL: the program's own terminal, file number 1 (see terminal_open). */
    const bool may_be_terminal = !quoted_create && !is_scratch && requested_file_no == 0
        && (parsed_user[0] == '\0' || strcmp(parsed_user, "SYSTEM") == 0);
    if (may_be_terminal && strcmp(parsed_name, "TERMINAL") == 0) {
        return terminal_open(effective_filename);
    }
    /* "TERMINAL" in quotes (make a new file of that name?) was not measured: -102, the caller
     * stops the program by name. */
    if (quoted_create && strcmp(parsed_name, "TERMINAL") == 0) {
        mon_log(MON_LOG_WARN, "MON OPEN: quoted TERMINAL was not measured -> -102");
        return -102;
    }

    /* "(DIR:USER)NAME" with an entered directory: the directory and the user are found whole or short among that
     * directory's users (mon_name_owner, as 256B and DELETE-FILE find them), not in the main directory's user list.
     * Lane 2 as SYSTEM with floppies 210691C02-EN-01D and 211093A00-EN-01D entered (nd-lang probe MONFN, the NOTIS
     * lane, run prbfn1, 2026-12-24): (210691:FLOPPY-USER)DS-INSTALL, (210691:F)DS-INSTALL and (211093:f)in- opened
     * the floppy's file. The name is looked up again with the whole directory and user. A user the directory does
     * not have (046B) and a short user that fits two of its users (045B) were not measured for an open and stop by
     * name. A name in quotes (a new file) and a scratch name are left as before. This comes before the path is
     * made: mon_translate_path makes the user's folder, and a folder of the short name would then be its exact fit. */
    char whole_dir_name[200];
    bool dir_named = false;
    {
        const size_t elen = mon_strlen_sintran(effective_filename);
        const char* close = memchr(effective_filename, ')', elen);
        const char* colon = close ? memchr(effective_filename, ':', (size_t)(close - effective_filename)) : NULL;
        /* "(:)NAME" (no directory, no user) is the logged-in user's own directory: the path below takes it
         * (mon_path.c, L07 carve SEPOB). Lane 2, the NOTIS lane's RG install (run ~/notis-lane/l2/nrg1):
         * (:)INST-RG-100-C:PROG, not there, gave 56B NO SUCH FILE NAME. */
        const bool own_dir = colon && colon == effective_filename + 1 && close == colon + 1;
        if (!quoted_create && !is_scratch && elen > 0u && effective_filename[0] == '(' && colon && !own_dir) {
            SintranFileName fn;
            char owhy[200];
            memset(&fn, 0, sizeof fn);
            const size_t dl = (size_t)(colon - effective_filename - 1), ul = (size_t)(close - colon - 1);
            /* "(:USER)NAME": an empty directory part with a user is that user in the main directory, as "(USER)NAME".
             * Lane 2 (MON lane low's boot 9c, probe M50E, 2026-12-25, as SYSTEM, T 3, an empty type; INSTALL-UNIQ gives
             * "(:DIALOG-SYS)DUMMY:"): (:DIALOG-SYS)DUMMY: 047B, (:SYSTEM)ZQNOFILE: 056B, (:SYSTEM)M50E:MAC opened as
             * M50E:MAC. The name goes on below as "(USER)NAME", where those answers are made. */
            if (dl == 0u && ul > 0u && ul < sizeof fn.user) {
                const size_t rest = elen - (size_t)(close + 1 - effective_filename);
                const int w = snprintf(whole_dir_name, sizeof whole_dir_name, "(%.*s)%.*s", (int)ul, colon + 1,
                                       (int)rest, close + 1);
                if (w < 0 || (size_t)w >= sizeof whole_dir_name) {
                    snprintf(s_open_why, sizeof s_open_why, "a file name this long with the user");
                    return MON_OPEN_NAME_REFUSED;
                }
                effective_filename = whole_dir_name;
                mon_parse_sintran_name(effective_filename, parsed_user, sizeof(parsed_user), parsed_name,
                                       sizeof(parsed_name), parsed_ext, sizeof(parsed_ext));
            } else if (dl == 0u || dl >= sizeof fn.dir || ul >= sizeof fn.user) {
                snprintf(s_open_why, sizeof s_open_why, "a directory or user part of this length in (DIR:USER)");
                return MON_OPEN_NAME_REFUSED;
            }
            if (dl > 0u) {
            for (size_t i = 0; i < dl; i++) fn.dir[i] = (char)toupper((unsigned char)effective_filename[1 + i]);
            for (size_t i = 0; i < ul; i++) fn.user[i] = (char)toupper((unsigned char)colon[1 + i]);
            const int ro = mon_name_owner(&fn, owhy, sizeof owhy);
            /* a directory not entered (026B) or a short name for two (027B): the path below gives them, as before */
            if (ro == 026 || ro == 027) {
                fn.dir[0] = '\0';
            } else if (ro != 0) {
                snprintf(s_open_why, sizeof s_open_why, "the name's (DIR:USER) part: %s",
                         ro == 046 ? "the directory has no such user (046B; not measured for an open)"
                         : ro == 045 ? "the short user fits two users of the directory (045B; not measured for an open)"
                         : owhy);
                return MON_OPEN_NAME_REFUSED;
            }
            if (ro == 0) {
                const size_t rest = elen - (size_t)(close + 1 - effective_filename);
                const int w = fn.dir[0] ? snprintf(whole_dir_name, sizeof whole_dir_name, "(%s:%s)%.*s", fn.dir, fn.user,
                                                   (int)rest, close + 1)
                                        : snprintf(whole_dir_name, sizeof whole_dir_name, "(%s)%.*s", fn.user,
                                                   (int)rest, close + 1);
                if (w < 0 || (size_t)w >= sizeof whole_dir_name) {
                    snprintf(s_open_why, sizeof s_open_why, "a file name this long with the whole directory and user");
                    return MON_OPEN_NAME_REFUSED;
                }
                effective_filename = whole_dir_name;
                snprintf(parsed_user, sizeof parsed_user, "%s", fn.user);
                dir_named = fn.dir[0] != '\0';
            }
            }
        }
    }

    /* Translate SINTRAN path to host path. For a LOOKUP (opening an existing
     * file) apply the verified GFILI own-directory-then-(SYSTEM) fallback; for a
     * CREATE (quoted name or scratch ":TYPE") stay in the own/named directory so
     * the new file is not shadowed by a same-named SYSTEM file. */
    char host_path[256];
    int xlate = (quoted_create || is_scratch)
        ? mon_translate_path(effective_filename, effective_filetype, host_path, sizeof(host_path))
        : mon_translate_path_lookup(effective_filename, effective_filetype, host_path, sizeof(host_path));
    if (xlate != 0) {
        /* A '/' or '\' in the name, a user "." or "..", or a host path that does not fit. The name
         * itself is never taken as a host path: it could name USERS.JSON. What SINTRAN III answers
         * to such a name at an open was not measured (DELETE-FILE: 021B, M70 cases 27, 28). */
        snprintf(s_open_why, sizeof s_open_why, "%s", mon_translate_path_why());
        return MON_OPEN_NAME_REFUSED;
    }

    /* A user that is not in the root's user list: 047B NO SUCH USER NAME IN MAIN DIRECTORY under
     * SINTRAN III VSX/500 L on lane 2, with access codes 0 to 3, where a user that is there and a
     * file that is not gives 056B (nd-lang probe MONUN, docs/measurements/
     * reentrant-subsystem-start-2026-12-09.md section 9; BG-UI0-EN-C04 opens
     * (NOTIS)BG-148-EN-C:NDPF and prints SINTRAN's text for it). A name in quotes (a new file)
     * and a scratch name were not measured and are left to the lookup below. Made after the
     * name check above, so a user of dots only is still refused by name. mon_user_match answers
     * -1 when the user list cannot be read or the user part is a form not handled; then this
     * test is not made. */
    /* A shortened user is the one user it fits: (SYS)COBOL-100-H00:PROG, access 1, opened SYSTEM's
     * file on lane 2 (COBOL-100-H00 after COMPILE, nd-lang lane B trace cobol2-guest-mon-trace.txt
     * line 10893). The name is then looked up again with the whole user. A shortening that fits
     * several users was not measured for an open and stops by name; a user part with a directory
     * in it (DIR:USER) is left to the lookup as before. */
    char whole_user_name[160];
    if (!quoted_create && !is_scratch && !dir_named && parsed_user[0] != '\0' &&
        strchr(parsed_user, ':') == NULL) {
        char who[sizeof parsed_user];
        char user_why[160];
        const int um = mon_user_match_shortened(parsed_user, strlen(parsed_user), who, sizeof who,
                                                user_why, sizeof user_why);
        if (um == 047) {
            mon_log(MON_LOG_WARN, "MON OPEN: no user '%s' -> 047B", parsed_user);
            return MON_OPEN_NO_SUCH_USER;
        }
        if (um == 045) {
            snprintf(s_open_why, sizeof s_open_why,
                     "the user (%s) in the name fits several users (not measured for an open)", parsed_user);
            return MON_OPEN_NAME_REFUSED;
        }
        if (um == 0 && strcmp(who, parsed_user) != 0) {
            const size_t elen = mon_strlen_sintran(effective_filename);
            const char* close = memchr(effective_filename, ')', elen);
            if (!close) {
                snprintf(s_open_why, sizeof s_open_why, "a shortened user with no ')' after it");
                return MON_OPEN_NAME_REFUSED;
            }
            const size_t rest = elen - (size_t)(close + 1 - effective_filename);
            if (strlen(who) + rest + 3u > sizeof whole_user_name) {
                snprintf(s_open_why, sizeof s_open_why, "a file name this long with the whole user");
                return MON_OPEN_NAME_REFUSED;
            }
            snprintf(whole_user_name, sizeof whole_user_name, "(%s)%.*s", who, (int)rest, close + 1);
            effective_filename = whole_user_name;
            snprintf(parsed_user, sizeof parsed_user, "%s", who);
            if (mon_translate_path_lookup(effective_filename, effective_filetype, host_path,
                                          sizeof(host_path)) != 0) {
                snprintf(s_open_why, sizeof s_open_why, "%s", mon_translate_path_why());
                return MON_OPEN_NAME_REFUSED;
            }
        }
    }

    /* Ensure parent directory exists for scratch files */
    if (is_scratch) {
        char dir_path[256];
        strncpy(dir_path, host_path, sizeof(dir_path) - 1);
        dir_path[sizeof(dir_path) - 1] = '\0';
        char* last_slash = strrchr(dir_path, '/');
#ifdef _WIN32
        char* last_backslash = strrchr(dir_path, '\\');
        if (last_backslash > last_slash) last_slash = last_backslash;
#endif
        if (last_slash) {
            *last_slash = '\0';
            mon_ensure_directory(dir_path);
        }
    }

    /* Determine fopen mode based on access code
     * Per SINTRAN MASTER reference ND-860228.2 EN:
     *   0 = Sequential write
     *   1 = Sequential read
     *   2 = Random read or write
     *   3 = Random read only
     *   4 = Sequential read or write
     *   5 = Sequential write append
     *   6-9 = Various contiguous/extend modes
     */
    const char* fmode;
    bool allows_write = false;
    switch (access_mode) {
        case ACCESS_SEQ_READ:      /* 1 */
        case ACCESS_RAND_READ:     /* 3 */
        case ACCESS_RAND_READ_CTG: /* 7 */
            fmode = "rb";
            break;
        case ACCESS_SEQ_WRITE:     /* 0 */
            /* "r+b", NOT "wb". "wb" truncates an existing file to zero the
             * moment it is opened, before the guest has written a single
             * byte, so a program that opens its output and then aborts - or
             * never writes - destroys whatever was there.
             *
             * SETTLED 2026-08-17 by carving the SINTRAN L file system segment
             * (FILSYS symbols; write-up in NDInsight
             * SINTRAN/ND500/nd-500-mon/CARVE-ANSWER-FOUR-OPEN-QUESTIONS-2026-08-17.md,
             * question 4). Real SINTRAN splits the two halves:
             *
             *   - OPEN does NOT touch the object entry on disk. SOFT@066123B
             *     copies the stored max byte pointer (object entry word 62B)
             *     into the in-core datafield word 21B, and for access code 0
             *     alone then OVERWRITES that datafield word with -1
             *     (066360B-066374B). The file on disk still holds its old byte
             *     count and pages at this point.
             *   - CLOSE writes it back. FCL2@070132B stores datafield word 21B
             *     into object entry word 62B (071311B-071314B), so a program
             *     that opens access 0, writes nothing and closes leaves the
             *     file at byte count 0.
             *
             * So "r+b" here is CORRECT and must stay: SINTRAN does not destroy
             * data at open either. What is still MISSING is the close-time half
             * - for an access-0 file the session's highest written byte should
             * be tracked from 0 (not from the old size) and the host file
             * truncated to that length at CLOSE, and reads through an access-0
             * file number should see an empty file before then. Neither is
             * implemented; a program that rewrites an access-0 file with FEWER
             * bytes than it held keeps the old tail, which real SINTRAN would
             * have dropped.
             *
             * Note this is NOT the explanation for the 2,316,049-byte :DOM
             * found at 0 bytes. That was traced separately the same day: a
             * quoted destination is created empty at open and filled only by
             * segment writeback at close, so any interrupted run leaves 0
             * bytes. The linker never opens with access code 0 at all - it uses
             * 1, 2 and 3, and OPEN-DOMAIN uses 2. */
            fmode = "r+b";
            allows_write = true;
            break;
        case ACCESS_RAND_RDWR:     /* 2 */
        case ACCESS_SEQ_RDWR:      /* 4 */
        case ACCESS_RAND_RDWR_CTG: /* 6 */
        case ACCESS_RAND_RDWR_RT:  /* 8 */
            fmode = "r+b";
            allows_write = true;
            break;
        case ACCESS_SEQ_APPEND:    /* 5 */
        case ACCESS_RAND_EXTEND:   /* 9 */
            fmode = "ab";
            allows_write = true;
            break;
        default:
            fmode = "rb";
            break;
    }

    /* Try to open the host file. For a QUOTED CREATE the existence probe must
     * NOT be the access-mode fopen: write modes ("wb"/"ab" for access 0/5)
     * CREATE the host file as a side effect, so the probe always "found" a
     * file and every quoted create with write access self-defeated with 076B
     * (PLANC's OPEN(f,'W','"NAME"','TYPE') - access code 0 = sequential write
     * - could never create a file). Probe with "rb", which never creates. */
    MonHostFile* fp;
    if (quoted_create) {
        fp = hf_open(host_path, "rb");
    } else {
        fp = hf_open(host_path, fmode);
    }

    if (!fp && mon_host_not_plain(host_path)) {
        mon_log(MON_LOG_WARN, "MON OPEN: '%s' is no plain host file", host_path);
        return MON_OPEN_NOT_PLAIN;
    }

    /* CREATE semantics, byte-verified against the SINTRAN GCFIL/CROBJ/GFILI
     * resolver (carve 006-S3FS: GCFIL @064670B, CROBJ @063726B, GFILI @057173B;
     * see CARVE-ANSWER-OPEN-QUOTED-FILENAME.md):
     *
     *  - A QUOTED name creates the file if it is absent, and errors 076B "File
     *    already exists" if it is present (CROBJ - never truncates/overwrites).
     *  - A scratch file (":TYPE" syntax) is created on open by definition.
     *  - An UNQUOTED name is LOOKUP-ONLY (GFILI): if it is missing, OPEN returns
     *    056B "No such file name" for EVERY access code. SINTRAN III has NO
     *    write-open-creates - a plain write-open of a missing file does not create
     *    it. (Callers that need a new file either quote the name or @CREATE-FILE /
     *    MON 221B it first - which is what NC does for its scratch CAT file.)
     *
     * This replaces a non-standard auto-create-on-write that diverged from real
     * hardware. */
    if (quoted_create) {
        if (fp) {
            mon_hf_close(fp);
            mon_log(MON_LOG_WARN, "MON OPEN: quoted name but '%s' already exists -> 076B", host_path);
            return -62;  /* 076B File already exists */
        }
        /* Access code 10 with a new name in quotes made the file under SINTRAN III (nd-lang
         * tests/moncall M50 case 10, ND-500), and so did 11 (probe G50V case 16). */
        fp = hf_open(host_path, "w+b");  /* absent + quoted -> create */
        if (fp) {
            /* The new file gets the creator's default file access, as G50RQ:DATA did under
             * SINTRAN III (nd-lang probe G50R case 18, read back with ndtool --stat). */
            char why[1200];
            int oir = 0;
            if (mon_rights_new_file(host_path, mon_config_get_current_user(), why, sizeof why) != 0 ||
                file_dates_new(host_path, why, sizeof why) != 0 ||
                (oir = object_index_at_create(host_path, why, sizeof why)) != 0) {
                mon_log(MON_LOG_WARN, "MON OPEN: %s", why);
                snprintf(s_open_why, sizeof s_open_why, "the new file %s: %s", host_path, why);
                mon_hf_close(fp);
                mon_hf_remove(host_path);
                (void)mon_xat_remove(host_path);
                /* every entry of the owner's object blocks used: nothing made, the caller answers 077B
                 * (nd-lang probe MFULL, lane 2) */
                return oir == MON_FILE_CREATE_TOO_MANY ? MON_FILE_CREATE_TOO_MANY : MON_OPEN_SIDE_FILE_BAD;
            }
        }
    } else if (!fp && is_scratch && allows_write) {
        fp = hf_open(host_path, "w+b");  /* scratch files are created on open */
    }

    bool abbrev_resolved = false;  /* host_path now names the stored file (an abbreviation) */
    if (!fp && (!allows_write || (!quoted_create && !is_scratch))) {
        /* The literal name did not exist. SINTRAN allows an abbreviated name
         * for a file that must exist (not when creating a file), so resolve it
         * against the directory using the carved COMPS/GOBJI rules. That holds
         * for a write access too: MSA-AB opened MSA-ABCD:DATA with access 0 as
         * with access 1 under SINTRAN III on lane 2 (nd-lang probe MONSA 01, 05). */
        char resolved[256];
        int rc = sintran_resolve_abbrev(host_path, resolved, sizeof(resolved));
        if (rc == 0) {
            fp = hf_open(resolved, fmode);
            if (fp) {
                mon_log(MON_LOG_INFO, "MON OPEN: '%s' resolved to '%s'", host_path, resolved);
                snprintf(host_path, sizeof(host_path), "%s", resolved);
                abbrev_resolved = true;
            } else if (mon_host_not_plain(resolved)) {
                mon_log(MON_LOG_WARN, "MON OPEN: '%s' is no plain host file", resolved);
                return MON_OPEN_NOT_PLAIN;
            }
        } else if (rc == -47) {
            mon_log(MON_LOG_WARN, "MON OPEN: Ambiguous file name '%s'", host_path);
            return -47;  /* Error 57B: Ambiguous file name */
        }

        /* SINTRAN own-dir-then-SYSTEM fallback applies to ABBREVIATED names too:
         * when the abbreviation did not resolve in the caller's own directory,
         * and no (USER) was named and this is not a scratch name, scan user
         * SYSTEM the same COMPS way (GFILI @057173B -> GSYSI @055540B ->
         * GOBJI @056326B, carve 006-S3FS). The exact-name SYSTEM fallback in
         * mon_translate_path_lookup cannot match a versioned stored name
         * (e.g. DDBTABLES-G:VTM -> DDBTABLES-G06:VTM), so it is done here, where
         * the directory scan lives. host_path was left as the own-dir path on a
         * total miss, so its basename is the requested NAME.TYPE to match. */
        if (!fp && parsed_user[0] == '\0' && !is_scratch
            && strncmp(parsed_name, "SCRATCH-", 8) != 0) {
            const char* root = mon_config_get_sintran_root();
            if (!root || !root[0]) root = ".";
            const char* slash = host_last_separator(host_path);
            const char* base = slash ? slash + 1 : host_path;
            char sys_host[512];
            if ((size_t)snprintf(sys_host, sizeof(sys_host), "%s/SYSTEM/%s", root, base)
                    < sizeof(sys_host)) {
                int src = sintran_resolve_abbrev(sys_host, resolved, sizeof(resolved));
                if (src == 0) {
                    fp = hf_open(resolved, fmode);
                    if (fp) {
                        mon_log(MON_LOG_INFO,
                                "MON OPEN: SYSTEM abbrev fallback '%s' -> '%s'",
                                sys_host, resolved);
                        snprintf(host_path, sizeof(host_path), "%s", resolved);
                        abbrev_resolved = true;
                    } else if (mon_host_not_plain(resolved)) {
                        mon_log(MON_LOG_WARN, "MON OPEN: '%s' is no plain host file", resolved);
                        return MON_OPEN_NOT_PLAIN;
                    }
                } else if (src == -47) {
                    mon_log(MON_LOG_WARN,
                            "MON OPEN: Ambiguous file name in SYSTEM '%s'", sys_host);
                    return -47;  /* Error 57B: Ambiguous file name */
                }
            }
        }
    }

    /* TERM, with access 2, gave file number 1 under SINTRAN III as TERMINAL did (probe G5TM
     * case 4). Taken here as an abbreviation of TERMINAL when no file of the user or of
     * SYSTEM has the name: inference from SINTRAN's abbreviated names; which name wins when a
     * file also starts that way was not measured. */
    if (!fp && may_be_terminal && mon_name_is_terminal(parsed_name)) {
        return terminal_open(effective_filename);
    }

    if (!fp) {
        /* A user with no pages: NO SPACE IN DEFAULT DIRECTORIES (073B), not 056B. SINTRAN's name lookup (GFILI,
         * SEPOB) asks GDEFD (055263B, 006-S3FS) for the user's default directory; GDEFD walks the entered
         * directories, reads the user's entry in each (RUSER), takes the first whose double word (LDD ,X 43)
         * is not zero, and gives SAA 73 at 055372B when none is. That the double is the pages reserved is
         * read from lane 2, not from the code: GIVE-USER-SPACE turned 073B into 056B (BUGS M170). Measured
         * for an open: SSY-SERVER-A05's 220B of (ND-OPERATIONS)SSY-SYSF-A05:DATA with ND-OPERATIONS at
         * 0 pages out of 0 gave 073B on lane 2 (nd-lang R232.cmds with nd100x's guest MON trace). As in
         * find_existing, only for a name with no directory part, and only when the file is not found. */
        const char *owner = parsed_user[0] ? parsed_user : mon_config_get_current_user();
        if (!is_scratch && owner && owner[0] && !strchr(owner, ':') &&
            mon_config_user_has_no_pages(owner))
        {
            mon_log(MON_LOG_WARN, "MON OPEN: '%s' not there and user '%s' has no pages -> 073B",
                    host_path, owner);
            return MON_OPEN_NO_SPACE_DEFAULT_DIR;
        }
        mon_log(MON_LOG_WARN, "MON OPEN: Cannot open host file '%s'", host_path);
        return -46;  /* Error 46: No such filename */
    }

    /* Get file size with error checking */
    uint64_t host_size = 0;
    if (mon_hf_size(fp, &host_size) != 0) {
        mon_log(MON_LOG_WARN, "MON OPEN: Cannot read the size of '%s'", host_path);
        mon_hf_close(fp);
        return -46;
    }
    long file_size = host_size > (uint64_t)LONG_MAX ? -1 : (long)host_size;
    if (file_size < 0) {
        mon_log(MON_LOG_WARN, "MON OPEN: Cannot determine size of '%s'", host_path);
        mon_hf_close(fp);
        return -46;
    }
    /* Check for overflow on 64-bit systems */
    if ((unsigned long)file_size > UINT32_MAX) {
        mon_log(MON_LOG_WARN, "MON OPEN: File '%s' too large (%ld bytes, max %u)",
                host_path, file_size, UINT32_MAX);
        mon_hf_close(fp);
        return -46;
    }

    /* The file's access word against the access code (mon_file_rights.c: the table measured
     * on lane 2 with nd-lang probes G50R and G50S, and which tier applies to whom). A scratch
     * file is the program's own and is not checked. So is a SCRATCH-NNNNN name: on SINTRAN it
     * is a file of the user who made it (NC makes SCRATCH-00001:CAT with 221B and opens it
     * again), and only ndmonlib's host layout puts it in the SCRATCH folder (mon_translate_path
     * routes such names there; 221B treats them as scratch files too), so that folder is not its
     * owner. That SINTRAN checks the access before it looks for the file among the program's
     * open files is inference: no probe opened a file twice without the right. */
    if (!is_scratch && strncmp(parsed_name, "SCRATCH-", 8) != 0) {
        char why[1200];
        unsigned tier;
        /* 220B DirectOpen for SYSTEM or RT (owner_rights): the file's own tier, whoever owns it.
         * Lane 2 (nd-lang probe MONDA, docs/measurements/moncall-220b-other-user-2026-12-10.md),
         * as SYSTEM, as user RT and from an RT program, on LANE2's files: own RW public N opened
         * with 1, 0 and 2 and gave 110B with 5; own N public R gave 111B with 1 and 106B with 0;
         * all N gave 111B. 50B on the same files gave the public tier's answers. */
        unsigned word;
        char owner[64];
        /* An RT program opens as user RT: nd-lang probes MONDA and MONDB (docs/measurements/
         * moncall-220b-access-rt-2026-12-10.md), RT programs started by SYSTEM and by user RT gave
         * user RT's answers in every case, also with 50B on SYSTEM's files (own RW public N and
         * own N public R both 111B), where SYSTEM itself opened the first. */
        const char* opener = mon_session()->rt_program != NULL ? mon_session_rights_user(mon_session())
                                                                : mon_config_get_current_user();
        const int rrc = owner_rights
            ? mon_rights_of_file(host_path, &word, owner, sizeof owner, why, sizeof why)
            : mon_rights_for_user(host_path, opener, &tier, why, sizeof why);
        if (rrc != 0) {
            mon_log(MON_LOG_WARN, "MON OPEN: %s", why);
            snprintf(s_open_why, sizeof s_open_why, "%s: %s", host_path, why);
            mon_hf_close(fp);
            return MON_OPEN_SIDE_FILE_BAD;
        }
        if (owner_rights) tier = word & 0x1Fu;
        const int contiguous = file_contiguous(host_path);
        int refused = mon_rights_open_error(access_mode, tier, contiguous);
        if (refused == MON_RIGHTS_NOT_MEASURED) {
            mon_log(MON_LOG_WARN, "MON OPEN: access code %d with tier %02o on '%s' was not measured",
                    access_mode, tier, host_path);
            mon_hf_close(fp);
            return MON_OPEN_RIGHTS_NOT_MEASURED;
        }
        if (refused != 0) {
            mon_log(MON_LOG_WARN, "MON OPEN: '%s' access code %d, tier %02o -> %03oB",
                    host_path, access_mode, tier, (unsigned)refused);
            mon_hf_close(fp);
            return MON_OPEN_NO_RIGHT_BASE - refused;
        }
    }

    /* A file that is open already, in this session or another (share_answer). The same host file
     * is found by its device and inode (POSIX), or by its full path without regard to case
     * (Windows, where MinGW's stat gives every file inode 0), so an abbreviated or typed name of
     * it counts too. An ND-500 open with 11B held nothing (log-in-out section 4: every later open of
     * another terminal was given); a second open by the same terminal was not measured there. */
    MonOpenFile share_want;
    MonOpenFile* share = NULL;
    MonShareState share_state = share_first(access_mode);
    const bool holds = !(nd500 && access_mode == ACCESS_RAND_EXTEND);
    if (!share_key(host_path, fp, &share_want)) {
        mon_log(MON_LOG_WARN, "MON OPEN: the host does not say which file '%s' is", host_path);
        snprintf(s_open_why, sizeof s_open_why, "the host does not say which file %s is (device and inode)",
                 host_path);
        mon_hf_close(fp);
        return MON_OPEN_SIDE_FILE_BAD;
    }
    for (int i = 0; i < FILE_TABLE_SIZE; i++) {
        const OpenFileEntry* e = &mon_session()->open_files[i];
        MonOpenFile have;
        if (e->in_use && e->host_file && !e->share && share_key(e->host_path, e->host_file, &have) &&
            share_same(&have, &share_want)) {
            mon_log(MON_LOG_WARN, "MON OPEN: '%s' is open with 11B by this ND-500 program", host_path);
            mon_hf_close(fp);
            return -100;
        }
    }
    share = share_find(&share_want);
    if (share) {
        MonShareState after;
        const int again = share_answer(share, mon_session(), access_mode, &after);
        if (again != 0) {
            mon_log(MON_LOG_WARN, "MON OPEN: '%s' is open (%u opens, state %d), access %d -> %d",
                    host_path, share->opens, (int)share->state, access_mode, again);
            mon_hf_close(fp);
            return again;
        }
        share_state = after;
    }

    /* Access codes 10 and 11 from an ND-500 program pass SINTRAN III's code check (the
     * caller, mon_50B_OpenFile, refuses the others; BUGS.md M23) and open a file that is
     * there: nd-lang tests/oracle/filelib/H02, OPEN with WRITE (10) and READ (11) on an
     * existing file, printed "open" under SINTRAN III VSX/500 L on nd100x, twice on two
     * boots; 11 on a file that does not exist gave 056B (M50 case 11). What a transfer
     * through such a file does is not measured: the host file is opened for read only
     * ("rb", the default above) and every transfer handler stops the program by name
     * (MON_FILE_ACCESS_UNMEASURED in mon_file_table.h). (An ND-100 program gets 104B for
     * 12B and 13B even on a missing file; no ND-100 form of 50B in ndmonlib yet.) */

    /* The parity flag of the file (NAME.TYPE.xat, "ndfs.parity"; mon_xat.h): SINTRAN keeps it
     * with even parity in bit 7, the host copy is plain. Every read adds the bit and every write
     * strips it (file_get / file_put below). A side file that cannot be read, or a flagged file
     * with a byte that has bit 7 set already, is refused by name: guessing would hand the
     * program wrong bytes. */
    bool parity_flag = false;
    if (!is_scratch) {
        char why[1200];
        int flag = mon_xat_get_bool(host_path, MON_XAT_PARITY_KEY, why, sizeof why);
        if (flag < 0) {
            mon_log(MON_LOG_WARN, "MON OPEN: %s", why);
            snprintf(s_open_why, sizeof s_open_why, "%s: %s", host_path, why);
            mon_hf_close(fp);
            return MON_OPEN_SIDE_FILE_BAD;
        }
        if (flag > 0) {
            /* read through a handle of its own: an append open ("ab") cannot be read */
            uint8_t chunk[4096];
            size_t got;
            bool eight_bit = false;
            MonHostFile* scan = hf_open(host_path, "rb");
            uint64_t at = 0;
            long r;
            while (scan && !eight_bit && (r = mon_hf_pread(scan, at, chunk, sizeof chunk)) > 0) {
                got = (size_t)r;
                at += got;
                for (size_t k = 0; k < got; k++) {
                    if (chunk[k] & 0x80u) {
                        eight_bit = true;
                        break;
                    }
                }
            }
            if (scan) mon_hf_close(scan);
            if (!scan || eight_bit) {
                mon_log(MON_LOG_WARN, "MON OPEN: '%s' is flagged " MON_XAT_PARITY_KEY
                        " but holds a byte with bit 7 set", host_path);
                mon_hf_close(fp);
                return MON_OPEN_PARITY_FLAG_BAD;
            }
            parity_flag = true;
        }
    }

    /* The open stamps the file's dates and counts (the open itself, not a transfer or the
     * close). Access codes 1, 3 and 7 read, 0 and 5 write, 2, 4 and 6 both (the codes of the
     * letters R RX RC, W WA, WX RW WC of CONNECT-FILE); 10B, 11B and 12B both, 13B read (nd-lang
     * probe G50V, FILE-STATISTICS after it, lane 2, ND-500; from an ND-100 program 10B and 11B
     * are taken to be the same). */
    if (!is_scratch) {
        char why[1200];
        const bool writes = access_mode == ACCESS_SEQ_WRITE || access_mode == ACCESS_RAND_RDWR ||
                            access_mode == ACCESS_SEQ_RDWR || access_mode == ACCESS_SEQ_APPEND ||
                            access_mode == ACCESS_RAND_RDWR_CTG ||
                            access_mode == ACCESS_RAND_RDWR_RT ||
                            access_mode == ACCESS_RAND_EXTEND || access_mode == ACCESS_ND500_10;
        const bool reads = access_mode != ACCESS_SEQ_WRITE && access_mode != ACCESS_SEQ_APPEND;
        if (file_dates_sync(host_path, why, sizeof why) != 0 ||
            file_dates_opened(host_path, reads, writes, why, sizeof why) != 0) {
            mon_log(MON_LOG_WARN, "MON OPEN: %s", why);
            snprintf(s_open_why, sizeof s_open_why, "%s: %s", host_path, why);
            mon_hf_close(fp);
            return MON_OPEN_SIDE_FILE_BAD;
        }
    }

    if (holds && !share) {
        share = malloc(sizeof *share);
        if (!share) {
            mon_log(MON_LOG_WARN, "MON OPEN: no memory for the record of '%s'", host_path);
            snprintf(s_open_why, sizeof s_open_why, "no memory for the open record of %s", host_path);
            mon_hf_close(fp);
            return MON_OPEN_SIDE_FILE_BAD;
        }
        *share = share_want;
        share->next = mon_system()->open_list;
        mon_system()->open_list = share;
    }

    /* Initialize entry */
    memset(entry, 0, sizeof(OpenFileEntry));
    entry->in_use = true;
    if (holds) {
        entry->share = share;
        share->opens++;
        share->state = share_state;
        share->last = mon_session();
        if (allows_write) share->writers++;
    }
    /* The owner type, flagged at the open (question 31): an RT program's open goes on the RT list. */
    entry->rt_owner = mon_session()->rt_program != NULL;
    if (entry->rt_owner)
    {
        if (share)
        {
            if (share->rt_opens++ == 0u)
            {
                share->rt_number =
                    (uint16_t)file_number; /* the number in the RT program's own table */
                snprintf(share->rt_path, sizeof share->rt_path, "%s", host_path);
            }
        }
        else
        {
            mon_system()->rt_opens_unlisted++;
        }
    }
    entry->is_scratch = is_scratch;
    entry->access_mode = access_mode;
    entry->current_position = 0;
    entry->block_size = 512;  /* Default block size */
    entry->host_file = fp;
    entry->host_pos = 0;
    entry->host_append = fmode[0] == 'a';   /* "ab": every write goes to the end, as fopen's append did */
    entry->parity_flag = parity_flag;
    /* A new file (made by this open, or empty when opened for writing): its parity flag is
     * decided when it is closed (close_host_file). */
    entry->parity_decide_at_close = allows_write && !is_scratch && !parity_flag && file_size == 0;
    entry->open_gen = mon_session()->file_generation;  /* owned by the program running at this depth */
    /* host_path is terminated inside its own buffer, which is no larger than the entry's */
    _Static_assert(sizeof entry->host_path >= sizeof host_path, "entry->host_path holds host_path");
    memcpy(entry->host_path, host_path, strlen(host_path) + 1u);

    /* Initialize ObjectEntry - use parsed name if available. An abbreviated name that was
     * resolved above opened a file stored under a longer name: the object entry holds the
     * STORED name, as SINTRAN III's does (ADA-DEMO opened ADA-DEMO-A00:ADA and 41B gave
     * 'ADA-DEMO-A00'', nd-lang docs/measurements/moncall-237b-214b-2026-12-01.md section 3).
     * The host file is NAME.TYPE, so the name is its base up to the last dot. */
    const char* obj_name = parsed_name[0] ? parsed_name : effective_filename;
    char stored_name[64];
    if (abbrev_resolved) {
        const char* sep = host_last_separator(host_path);
        const char* base = sep ? sep + 1 : host_path;
        const char* dot = strrchr(base, '.');
        size_t n = dot ? (size_t)(dot - base) : strlen(base);
        if (n > 0 && n < sizeof stored_name) {
            memcpy(stored_name, base, n);
            stored_name[n] = '\0';
            obj_name = stored_name;
        }
    }
    const char* obj_type = effective_filetype ? effective_filetype : (parsed_ext[0] ? parsed_ext : NULL);
    object_entry_init_file(&entry->object_entry, obj_name, obj_type,
                          (uint32_t)file_size, FILETYPE_INDEXED);
    entry->bytes_at_open = (uint32_t)file_size;
    entry->object_entry.current_open_count = 1;
    entry->object_entry.total_open_count = 1;
    entry->object_entry.object_index = (uint16_t)file_number;
    entry->object_entry.header = HEADER_USED;
    if (allows_write) {
        entry->object_entry.header |= HEADER_WRITE_OPEN;
    }

    /* A sequential-write open starts this session's length at ZERO, and CLOSE
     * applies it - so a program that opens access 0 and writes 100 bytes over a
     * 5000-byte file leaves a 100-byte file, and one that writes nothing leaves
     * an empty file.
     *
     * This is SINTRAN's own behaviour, carved from the L file system segment
     * (write-up in NDInsight
     * SINTRAN/ND500/nd-500-mon/CARVE-ANSWER-FOUR-OPEN-QUESTIONS-2026-08-17.md,
     * question 4): SOFT@066123B copies the object entry's stored max byte
     * pointer into datafield word 21B for every access code, then for access 0
     * ALONE overwrites that word with -1 at 066374B. Nothing is written to disk
     * yet - FCL2@070132B stores datafield 21B back into object entry word 62B
     * at close (071311B-071314B). Access codes 1 and 4 leave the stored count
     * alone; 5 and 11B set both pointers from it (append). So the truncation
     * belongs HERE at open as an intent, and at CLOSE as the write - never at
     * open as an ftruncate, which is why fmode above is "r+b" and not "wb".
     *
     * Scratch files are excluded: they are created empty here and unlinked at
     * close anyway, and the NC/CAT-500 pipeline hands one on between programs
     * via ND500X_KEEP_SCRATCH - nothing to gain, a working path to break. */
    if (access_mode == ACCESS_SEQ_WRITE && !is_scratch) {
        entry->object_entry.bytes_in_file = 0;
        entry->seq_write_length = true;
    }

    /* Set dates from host file stats */
    MonHostStat st;
    if (mon_hf_stat(host_path, &st) == 0 && st.exists) {
        entry->object_entry.date_created = unix_to_nd_date((time_t)st.ctime);
        entry->object_entry.date_read = unix_to_nd_date((time_t)st.atime);
        entry->object_entry.date_written = unix_to_nd_date((time_t)st.mtime);
    }

    mon_log(MON_LOG_INFO, "MON OPEN: Opened '%s' as file number %d (mode=%d%s)",
              host_path, file_number, access_mode, is_scratch ? ", scratch" : "");

    entry->nd500_opened = nd500;
    if (nd500_number != 0) {
        entry->nd500_number = nd500_number;
        mon_log(MON_LOG_INFO, "MON OPEN: file number %d is the program's %o", file_number,
                nd500_number);
        return (int)nd500_number;
    }
    return file_number;
}

int mon_file_create_empty(const char* host_path, bool replace_scratch, char* why, size_t why_max) {
    MonHostFile* fp = hf_open(host_path, "rb");
    if (fp) {
        mon_hf_close(fp);
        if (!replace_scratch) return MON_FILE_CREATE_EXISTS;
        /* a scratch file is temporary: made again empty */
        mon_log(MON_LOG_DEBUG, "MON CREATE: deleting the old scratch file '%s'", host_path);
        mon_hf_remove(host_path);
    }
    fp = hf_open(host_path, "wb");
    if (!fp) {
        snprintf(why, why_max, "CreateFile: the host file %s could not be made", host_path);
        return MON_FILE_CREATE_STOP;
    }
    mon_hf_close(fp);
    if (replace_scratch) return 0;
    /* CREATE-FILE gave G50RN:DATA the default file access of its user (nd-lang probe G50R
     * case 17, read back with ndtool --stat before case 21 changed it). */
    char rwhy[1200];
    if (mon_rights_new_file(host_path, mon_config_get_current_user(), rwhy, sizeof rwhy) != 0 ||
        file_dates_new(host_path, rwhy, sizeof rwhy) != 0) {
        mon_hf_remove(host_path);
        snprintf(why, why_max, "CreateFile: %s", rwhy);
        return MON_FILE_CREATE_STOP;
    }
    {
        const int oir = object_index_at_create(host_path, why, why_max);
        if (oir != 0) {
            mon_hf_remove(host_path);
            (void)mon_xat_remove(host_path);
            return oir == MON_FILE_CREATE_TOO_MANY ? MON_FILE_CREATE_TOO_MANY : MON_FILE_CREATE_STOP;
        }
    }
    return 0;
}

/* The free space of the host disk that holds dir, in 2048-byte pages. 1 and the count, or 0. */
static int host_free_pages(const char* dir, uint64_t* pages) {
#ifdef _WIN32
    ULARGE_INTEGER avail;
    if (!GetDiskFreeSpaceExA(dir, &avail, NULL, NULL)) return 0;
    *pages = (uint64_t)avail.QuadPart / 2048u;
#else
    struct statvfs sv;
    if (statvfs(dir, &sv) != 0) return 0;
    *pages = ((uint64_t)sv.f_bavail * (uint64_t)sv.f_frsize) / 2048u;
#endif
    return 1;
}

/* The why of a page count that cannot be charged. */
static int pages_stop(char* why, size_t why_max, const char* owner) {
    snprintf(why, why_max, "CreateFile with a page count: user %s has no good "
             MON_CONFIG_PAGES_RESERVED_KEY " and " MON_CONFIG_PAGES_USED_KEY " in "
             MON_CONFIG_USER_FILE " of the SINTRAN root, or it could not be written", owner);
    return MON_FILE_CREATE_STOP;
}

int mon_file_create_pages(const char* host_path, bool replace_scratch, uint32_t pages, char* why,
                          size_t why_max) {
    char owner[SINTRAN_MAX_USER + 1];
    char dir[512];
    char xwhy[1200];
    uint64_t room;
    int r;
    MonHostFile* fp;

    /* MCRFI: the name and the object entry come first (CROBJ 115605B), so a file that is
     * there gives 076B before the page count is looked at: 'ALC-A' made, then 'ALC-A' with -1
     * pages gave 076B (nd-lang probe ALC1 case 03, lane 2). */
    fp = hf_open(host_path, "rb");
    if (fp) {
        mon_hf_close(fp);
        if (!replace_scratch) return MON_FILE_CREATE_EXISTS;
    }
    /* 115630B-115634B: a count of 0 (both words) skips the page work: an indexed file. */
    if (pages == 0u) return mon_file_create_empty(host_path, replace_scratch, why, why_max);
    /* 115637B-115641B: LDD of the count, JAP: the high word negative gives 067B (probe ALC1
     * cases 01 and 10: -1 and 20000000000B; M221 case 05). */
    if ((int32_t)pages < 0) return MON_ERR_NO_CONTIGUOUS_SPACE;
    if (replace_scratch) {
        snprintf(why, why_max, "CreateFile of a scratch file with a page count was not measured");
        return MON_FILE_CREATE_STOP;
    }
    if (mon_path_owner(host_path, owner, sizeof owner) == 0) {
        snprintf(why, why_max, "CreateFile: %s lies in no user folder", host_path);
        return MON_FILE_CREATE_STOP;
    }
    /* 115643B: CUSED charges the owner (075B over the quota: ALC1 cases 05, 08, 09; M221 06). */
    r = mon_config_change_pages_used(owner, (int32_t)pages);
    if (r == MON_PAGES_OVER) return MON_ERR_NO_MORE_PAGES;
    if (r != MON_PAGES_CHANGED) return pages_stop(why, why_max, owner);
    /* The page run (115677B on, RSPAG): none gives 067B and 116044B hands the charge back
     * through CUSED (probe ALC2: 14000 and 12000 pages inside the quota but not on the pack
     * gave 067B and left the user's used pages as they were). */
    snprintf(dir, sizeof dir, "%s", host_path);
    {
        char* sep = (char*)host_last_separator(dir);
        if (sep) *sep = '\0';
    }
    if (!host_free_pages(dir, &room)) {
        (void)mon_config_change_pages_used(owner, -(int32_t)pages);
        snprintf(why, why_max, "CreateFile: the free space of the host disk under %s is not known", dir);
        return MON_FILE_CREATE_STOP;
    }
    if (room < (uint64_t)pages) {
        if (mon_config_change_pages_used(owner, -(int32_t)pages) != MON_PAGES_CHANGED)
            return pages_stop(why, why_max, owner);
        return MON_ERR_NO_CONTIGUOUS_SPACE;
    }
    r = mon_file_create_empty(host_path, false, why, why_max);
    /* A page count with start address 0 makes a contiguous file (manual 221B: NoOfPages 0 for an indexed
     * file; CREATE-FILE NAME,10 gave a contiguous file on lane 2, nd-lang
     * docs/measurements/sintran-commands-2026-12-02.md). The kind goes into the side file with the pages, so
     * the open check of access codes 6 to 10B knows it (file_contiguous): without it a PLANC OPEN 'D' (code 10B)
     * right after 221B stopped by name (nd-lang tests/oracle/filelib H02, M02). */
    if (r == 0 && (mon_xat_set_number(host_path, MON_XAT_PAGES_IN_FILE_KEY, (long)pages, xwhy, sizeof xwhy) != 0 ||
                   mon_xat_set_number(host_path, MON_XAT_FILE_TYPE_FLAGS_KEY, (long)FILETYPE_CONTIGUOUS, xwhy,
                                      sizeof xwhy) != 0)) {
        snprintf(why, why_max, "CreateFile: %s", xwhy);
        mon_hf_remove(host_path);
        (void)mon_xat_remove(host_path);
        r = MON_FILE_CREATE_STOP;
    }
    if (r != 0) (void)mon_config_change_pages_used(owner, -(int32_t)pages);
    return r;
}

int mon_file_release_pages(const char* host_path, char* why, size_t why_max) {
    char owner[SINTRAN_MAX_USER + 1];
    long n = 0;
    int r = mon_xat_get_number(host_path, MON_XAT_PAGES_IN_FILE_KEY, &n, why, why_max);
    if (r < 0) return -1;
    if (r == 0 || n == 0) return 0;
    if (n < 0 || n > 2147483647L || mon_path_owner(host_path, owner, sizeof owner) == 0) {
        snprintf(why, why_max, "%s: %s %ld, or the file lies in no user folder", host_path,
                 MON_XAT_PAGES_IN_FILE_KEY, n);
        return -1;
    }
    /* That a delete gives the pages back is an inference: the delete path of SINTRAN III was
     * not traced past the names DLPAG/DFPAG (NDInsight allocation.md section 9) and not
     * measured. */
    if (mon_config_change_pages_used(owner, -(int32_t)n) != MON_PAGES_CHANGED) {
        snprintf(why, why_max, "the %ld pages of %s could not be given back to user %s in "
                 MON_CONFIG_USER_FILE, n, host_path, owner);
        return -1;
    }
    return 0;
}

void mon_file_note_write(OpenFileEntry* entry) {
    if (!entry || !entry->in_use) return;
    if (entry->current_position > entry->object_entry.bytes_in_file) {
        entry->object_entry.bytes_in_file = entry->current_position;
    }
}

/* Wrapper for backwards compatibility - allocates file number automatically */
int mon_file_open(const char* filename, const char* filetype, uint8_t access_mode) {
    return mon_file_open_ex(filename, filetype, access_mode, 0);
}

int mon_file_close(int file_number) {
    file_number = mon_file_number_resolve(file_number);
    if (!mon_file_table_is_valid_file_number(file_number)) {
        return -52;  /* Error 52: Invalid parameter (not in 64-127 range) */
    }

    int index = file_number - FILE_NUMBER_MIN;
    OpenFileEntry* entry = &mon_session()->open_files[index];

    if (!entry->in_use) {
        mon_log(MON_LOG_WARN, "MON CLOSE: File number %d not open", file_number);
        return -53;
    }

    /* Log if file was mapped as segment (automatic disconnect per SINTRAN docs) */
    if (entry->mapped_as_segment) {
        mon_log(MON_LOG_INFO, "MON CLOSE: File %d auto-disconnected from segment %u",
                file_number, entry->mapped_segment_no);
    }

    /* Save path and scratch flag before closing */
    char host_path[256];
    strncpy(host_path, entry->host_path, sizeof(host_path) - 1);
    host_path[sizeof(host_path) - 1] = '\0';
    /* The terminal's scratch file is closed but never deleted (mon_open_terminal_scratch_file). */
    bool is_scratch = entry->is_scratch && !entry->is_terminal_scratch;

    /* Deferred SMAX length and sequential-write session length (apply_close_length) and the
     * parity flag of a new file - close_host_file, the same as the exit close-all path. */
    close_host_file(entry);

    mon_log(MON_LOG_INFO, "MON CLOSE: Closed file number %d ('%s')",
              file_number, host_path);

    /* Clear entry */
    memset(entry, 0, sizeof(OpenFileEntry));

    /* Delete scratch files - UNLESS persistence is requested. The VDM compiler
     * pipeline needs the scratch file (SCRATCHnn:DATA, file 0100 octal = 64) to
     * survive NC's close so the CAT-500 back-end can read the CAT intermediate
     * from it. Set ND500X_KEEP_SCRATCH=1 to keep scratch files on close. */
    if (is_scratch && host_path[0] != '\0') {
        if (getenv("ND500X_KEEP_SCRATCH")) {
            mon_log(MON_LOG_INFO, "MON CLOSE: Kept scratch file '%s' (ND500X_KEEP_SCRATCH)", host_path);
        } else {
            mon_hf_remove(host_path);
            mon_log(MON_LOG_INFO, "MON CLOSE: Deleted scratch file '%s'", host_path);
        }
    }

    return 0;
}

/* ============================================================
 * ObjectEntry Serialization
 * ============================================================ */

void object_entry_to_buffer(const ObjectEntry* entry, uint8_t buffer[64]) {
    memset(buffer, 0, 64);

    /* Offset 0-1: Header */
    write_be16(&buffer[0], entry->header);

    /* Offset 2-17: ObjectName (16 bytes, 0x27 terminated) */
    write_sintran_string(&buffer[2], entry->object_name, 16);

    /* Offset 18-21: Type (4 bytes, 0x27 terminated) */
    write_sintran_string(&buffer[18], entry->type, 4);

    /* Offset 22-23: NextVersion */
    write_be16(&buffer[22], entry->next_version);

    /* Offset 24-25: PrevVersion */
    write_be16(&buffer[24], entry->prev_version);

    /* Offset 26-27: AccessBits */
    write_be16(&buffer[26], entry->access_bits);

    /* Offset 28-29: FileType flags */
    write_be16(&buffer[28], entry->file_type);

    /* Offset 30-31: DeviceNumber */
    write_be16(&buffer[30], entry->device_number);

    /* Offset 32-33: Reserved */
    write_be16(&buffer[32], entry->reserved);

    /* Offset 34-35: ObjectIndex */
    write_be16(&buffer[34], entry->object_index);

    /* Offset 36-37: CurrentOpenCount */
    write_be16(&buffer[36], entry->current_open_count);

    /* Offset 38-39: TotalOpenCount */
    write_be16(&buffer[38], entry->total_open_count);

    /* Offset 40-43: DateCreated */
    write_be32(&buffer[40], entry->date_created);

    /* Offset 44-47: LastDateOpenedForRead */
    write_be32(&buffer[44], entry->date_read);

    /* Offset 48-51: LastDateOpenedForWrite */
    write_be32(&buffer[48], entry->date_written);

    /* Offset 52-55: PagesInFile */
    write_be32(&buffer[52], entry->pages_in_file);

    /* Offset 56-59: BytesInFile (stored as value-1) */
    /* The last byte's number; a file with no bytes has 37777777777B (41B of disk files, nd-lang probe
     * G50V, and of the empty scratch file SCRATCH05, probe MONUS). A
     * terminal's entry is not SINTRAN's (41B from an ND-500 program, not measured): 0 as before. */
    write_be32(&buffer[56], (entry->file_type & FILETYPE_TERMINAL) ? 0u : entry->bytes_in_file - 1u);

    /* Offset 60-63: FilePointer */
    write_be32(&buffer[60], entry->file_pointer);
}

/* As 41B answered probe G50V on lane 2 (SINTRAN III VSX/500 L, ND-500; nd-lang
 * docs/measurements/sintran-commands-2026-12-02.md section 6). */
int mon_file_object_entry(int file_number, uint8_t buffer[64], char* why, size_t why_max) {
    OpenFileEntry* e = mon_file_table_get(file_number);
    ObjectEntry o;
    unsigned word = 0, di = 0, ui = 0, oi = 0;
    uint32_t v = 0, flags = 0;
    char owner[SINTRAN_MAX_USER + 1], name_type[100];
    uint32_t bytes;
    int r;
    if (!e || !e->in_use) return -2;
    o = e->object_entry;
    if (e->is_scratch || e->is_terminal) {   /* no side file; M48 */
        object_entry_to_buffer(&o, buffer);
        return 0;
    }
    /* Bit 15 used, 14 open for write, 12 written (every open for write, and a file copied to
     * before; that the write date tells it is inference), 11 an open with code 6 or 7. The low
     * byte was 1 in every case. */
    o.header |= 1u;
    if (o.header & HEADER_WRITE_OPEN) o.header |= HEADER_MODIFIED;
    if (e->access_mode == ACCESS_RAND_RDWR_CTG || e->access_mode == ACCESS_RAND_READ_CTG)
        o.header |= 1u << 11;

    if (mon_rights_of_file(e->host_path, &word, owner, sizeof owner, why, why_max) != 0) return -1;
    o.access_bits = (uint16_t)word;
    /* One version, so the next and the previous are the file itself. */
    if (host_name_type(e->host_path, name_type, sizeof name_type) &&
        mon_config_get_object_index(owner, name_type, &di, &ui, &oi) && ui < 256u && oi < 256u) {
        o.object_index = (uint16_t)((ui << 8) | oi);
        o.next_version = o.prev_version = o.object_index;
        o.reserved = (uint16_t)ui;
    }

    r = mon_xat_get_u32(e->host_path, MON_XAT_DATE_CREATED_KEY, &v, why, why_max);
    if (r < 0) return -1;
    if (r) o.date_created = v;
    r = mon_xat_get_u32(e->host_path, MON_XAT_LAST_READ_KEY, &v, why, why_max);
    if (r < 0) return -1;
    if (r) o.date_read = v;
    r = mon_xat_get_u32(e->host_path, MON_XAT_LAST_WRITE_KEY, &v, why, why_max);
    if (r < 0) return -1;
    if (r) {
        o.date_written = v;
        if (v) o.header |= HEADER_MODIFIED;
    }
    r = mon_xat_get_u32(e->host_path, MON_XAT_OPEN_COUNT_KEY, &v, why, why_max);
    if (r < 0) return -1;
    if (r) o.total_open_count = (uint16_t)v;
    /* Word 17B as 216B last wrote it (MON_XAT_OBJECT_WORD_17_KEY); no key leaves the entry's own. */
    r = mon_xat_get_u32(e->host_path, MON_XAT_OBJECT_WORD_17_KEY, &v, why, why_max);
    if (r < 0) return -1;
    if (r) o.device_number = (uint16_t)v;

    /* A contiguous file holds the pages it was made with. */
    r = mon_xat_get_u32(e->host_path, MON_XAT_FILE_TYPE_FLAGS_KEY, &flags, why, why_max);
    if (r < 0) return -1;
    if (r == 0 || (flags & FILETYPE_CONTIGUOUS)) {
        r = mon_xat_get_u32(e->host_path, MON_XAT_PAGES_IN_FILE_KEY, &v, why, why_max);
        if (r < 0) return -1;
        if (r) {
            o.pages_in_file = v;
            o.file_type = FILETYPE_CONTIGUOUS;
        }
    }

    /* The byte count is stored at the close: 4999 of I0 while open with code 0 (case 17), and
     * 37777777777B of a new file with 4097 bytes written (WR). A length given with 73B was not
     * measured here and is given as before. An empty file has 37777777777B. */
    bytes = e->max_bytes_set ? o.bytes_in_file : e->bytes_at_open;
    object_entry_to_buffer(&o, buffer);
    write_be32(&buffer[56], bytes - 1u);
    return 0;
}

void object_entry_from_buffer(ObjectEntry* entry, const uint8_t buffer[64]) {
    memset(entry, 0, sizeof(ObjectEntry));

    entry->header = read_be16(&buffer[0]);
    memcpy(entry->object_name, &buffer[2], 16);
    memcpy(entry->type, &buffer[18], 4);
    entry->next_version = read_be16(&buffer[22]);
    entry->prev_version = read_be16(&buffer[24]);
    entry->access_bits = read_be16(&buffer[26]);
    entry->file_type = read_be16(&buffer[28]);
    entry->device_number = read_be16(&buffer[30]);
    entry->reserved = read_be16(&buffer[32]);
    entry->object_index = read_be16(&buffer[34]);
    entry->current_open_count = read_be16(&buffer[36]);
    entry->total_open_count = read_be16(&buffer[38]);
    entry->date_created = read_be32(&buffer[40]);
    entry->date_read = read_be32(&buffer[44]);
    entry->date_written = read_be32(&buffer[48]);
    entry->pages_in_file = read_be32(&buffer[52]);
    entry->bytes_in_file = read_be32(&buffer[56]) + 1;  /* Stored as value-1 */
    entry->file_pointer = read_be32(&buffer[60]);
}

/* ============================================================
 * ObjectEntry Initialization Helpers
 * ============================================================ */

void object_entry_init_terminal(ObjectEntry* entry, const char* name, uint16_t device_number) {
    memset(entry, 0, sizeof(ObjectEntry));
    entry->header = HEADER_USED;
    /* 16-byte fixed field: full 16 chars allowed, 0x27 terminator only when
     * shorter (SINTRAN object-entry layout - do NOT NUL-cap at 15). */
    {
        size_t n = name ? strlen(name) : 0;
        if (n > 16) n = 16;
        memcpy(entry->object_name, name, n);
        if (n < 16) entry->object_name[n] = SINTRAN_STRING_END;
    }
    entry->file_type = FILETYPE_TERMINAL;
    entry->device_number = device_number;
    entry->access_bits = 0x1F;  /* Full access */
    entry->current_open_count = 1;
    entry->total_open_count = 1;
}

void object_entry_init_file(ObjectEntry* entry, const char* name, const char* type,
                           uint32_t size_bytes, uint16_t file_type_flags) {
    memset(entry, 0, sizeof(ObjectEntry));
    entry->header = HEADER_USED;

    /* Fixed fields per SINTRAN object-entry layout: 16-char name / 4-char
     * type, 0x27 terminator only when shorter than the field. */
    if (name) {
        size_t n = strlen(name);
        if (n > 16) n = 16;
        memcpy(entry->object_name, name, n);
        if (n < 16) entry->object_name[n] = SINTRAN_STRING_END;
    }
    if (type) {
        size_t n = strlen(type);
        if (n > 4) n = 4;
        memcpy(entry->type, type, n);
        if (n < 4) entry->type[n] = SINTRAN_STRING_END;
    }

    entry->file_type = file_type_flags;
    entry->bytes_in_file = size_bytes;
    entry->pages_in_file = (size_bytes + SINTRAN_PAGE_SIZE - 1) / SINTRAN_PAGE_SIZE;
    entry->access_bits = 0x07;  /* Read/Write/Append for owner */
}

/* ============================================================
 * Console I/O Support
 * ============================================================ */

void mon_file_table_set_console(ConsoleIO* console) {
    if (console != mon_session()->console) {
        mon_console_read_wait_clear();
        mon_session()->tin_line_dead = false;   /* a new console is a new line */
        mon_driver_echo_set(mon_session(), false); /* 5ECHO starts off (mon_session.h) */
    }
    mon_session()->console = console;
}

ConsoleIO* mon_file_table_get_console(void) {
    return mon_session()->console;
}

/* Set by mon_console_line_waiting when the bytes waiting are not a whole line yet: the next
 * wait is for a byte not seen, not for any byte. */

void mon_console_wait_begin(MonInputWait* w) {
    MonSession* s = mon_session();
    ConsoleIO* c = s->console;
    memset(w, 0, sizeof *w);
    if (c) w->context = c->context;
    if (!s->console_wait_new && mon_tin_count() > 0) {   /* bytes already in */
        w->ready = 1;
        return;
    }
    if (s->console_wait_new) {
        s->console_wait_new = 0;
        if (c && c->wait_for_new_input) {
            w->wait = c->wait_for_new_input;
            return;
        }
    }
    if (c) w->wait = c->wait_for_input;   /* NULL: a headless or scripted console; host decides */
}

/* An echo byte of a typed line: to write_echo when the console has one, else to write_char. */
static void echo_out(ConsoleIO* con, int ch) {
    mon_terminal_page_before();   /* the echo counts for the stop on a full page (TFECHO) */
    if (con->write_echo) {
        con->write_echo(con->context, ch);
    } else if (con->write_char) {
        con->write_char(con->context, ch);
    }
    mon_terminal_page_after((uint8_t)ch);
}

int mon_feed_typed_line(MonTypedLine* l, int got) {
    ConsoleIO* con = mon_session()->console;
    if (!con || !con->read_char) return MON_FEED_ENDED;
    if (!got && !l->any) return MON_FEED_ENDED;
    while (got) {
        const int held = mon_tin_pop_raw();
        const int c = (held >= 0) ? held : con->read_char(con->context);
        if (c < 0) {                       /* EOF mid-line */
            if (l->n == 0) return MON_FEED_ENDED;
            break;                         /* deliver what we have */
        }
        /* ESCAPE user break, looked for on the byte itself: without it ESC was taken as line
         * input and a program reading device 0 (CODE-COVERAGE, PLANC) could not be aborted. */
        if (held < 0 && mon_is_escape_break(1, (uint8_t)c)) {
            (void)mon_terminal_page_input((uint8_t)c);   /* before CALL ESCAPE (13-MRES-SINI 110112B) */
            mon_last_error_user_break();   /* 321B function 7 then reads 0 5, as after 1B's break */
            return MON_FEED_ESCAPE;
        }
        /* Stop on a full page: a typed byte starts the count again; a NUL is thrown away
         * (13-MRES-SINI 110065B..110105B). */
        if (held < 0 && mon_terminal_page_input((uint8_t)c)) {
            if (mon_tin_count() == 0 && con->char_available && !con->char_available(con->context))
                return MON_FEED_MORE;
            continue;
        }
        l->any = 1;
        /* A console with the even-parity bit (ConsoleIO.even_parity) gives RETURN as 215B: the
         * line is read without bit 7, and 1B INBT puts the parity bit back on each byte. */
        const int b = con->even_parity ? (c & 0x7F) : c;
        if (b == '\r' || b == '\n') break;
        if (l->n < sizeof(l->text) - 1) l->text[l->n++] = (char)b;
        if (held < 0) echo_out(con, b);   /* echo */
        if (mon_tin_count() == 0 && con->char_available && !con->char_available(con->context))
            return MON_FEED_MORE;
    }
    l->text[l->n] = '\0';
    echo_out(con, '\r');                  /* echo the line terminator */
    echo_out(con, '\n');
    mon_set_command_buffer(l->text);       /* resets the read position; the retried read reads it */
    return MON_FEED_LINE;
}

int mon_console_wait_for_input(void) {
    MonInputWait w;
    mon_console_wait_begin(&w);
    return mon_console_wait_block(&w);
}

int mon_console_poll_user_break(void) {
    /* The bytes typed while the program computes come in now, in order, up to the first escape
     * character, which is left in the console for the test below (BUGS.md M36): so an ESCAPE typed
     * behind bytes typed ahead is seen at once. */
    mon_tin_arrive();
    if (!mon_session()->console || !mon_session()->console->peek_char) return 0;
    int c = mon_session()->console->peek_char(mon_session()->console->context);
    if (c < 0) return 0;
    /* The interactive user terminal is SINTRAN logical device 1; escape enable/
     * disable (71B DESCF / 72B EESCF) is tracked per device on that number. */
    if (mon_is_escape_break(1, (uint8_t)c) && mon_get_escape_local_off(1))
    {
        /* 303B ELOFF has escape and local off: the ESCAPE is taken and kept, the program goes on, and
         * the next 302B carries it out (nd-lang probe M2EL, lane 2; BUGS.md M83). Whether the bytes
         * typed before it are thrown away, as at a break, was not measured: they are left. */
        if (mon_session()->console->read_char)
            mon_session()->console->read_char(mon_session()->console->context);
        mon_session()->tin_escape_typed_on = false;
        mon_session()->escape_kept = true;
        return 0;
    }
    if (mon_is_escape_break(1, (uint8_t)c)) {
        (void)mon_terminal_page_input((uint8_t)c);   /* page count starts again (13-MRES-SINI 110073B) */
        if (mon_session()->console->read_char) mon_session()->console->read_char(mon_session()->console->context);  /* consume ESC */
        mon_session()->tin_escape_typed_on = false;
        /* The bytes typed before the ESCAPE are thrown away: lane 2, WHO-IS-ON RETURN typed during a
         * program's wait and then ESCAPE gave USER BREAK, and WHO-IS-ON was never echoed or run
         * (nd-lang docs/measurements/type-ahead-2026-12-09.md section 2 case f). Which routine empties
         * the buffer in SINTRAN III (ESCAPE, or the abort after it) is not read. */
        mon_tin_discard();
        mon_last_error_user_break();
        return 1;
    }
    return 0;  /* not a break (or escape disabled) - leave the byte for the program */
}

int mon_escape_handler_take(MonContext* ctx) {
    if (!mon_get_user_escape_enabled(1)) return 0;
    const uint16_t at = (uint16_t)(mon_get_user_escape_address(1) & 0xFFFFu);
    ctx->escape_to_handler = 1;
    ctx->escape_p = at;
    ctx->escape_a = 4u;          /* EUSLA (1B) and EUSLB (267B) */
    ctx->escape_t = 04214u;      /* EUSLA and EUSLB */
    ctx->escape_x = at;          /* the handler's address: EUSLA and EUSLB */
    ctx->escape_l = 0177777u;    /* EUSLA and EUSLB */
    return 1;
}

/* The LOCAL character into the handler 276B set (nd-lang probe LOCFB on lane 2, local-function-2026-12-07.md):
 * typed in a 267B wait, the program went on at the handler with the registers of an ESCAPE into a 300B
 * handler (EUSLB). The local character is 0 on terminal 1 and on terminal 39 alike (230B, probe ELOCA;
 * nd-lang docs/measurements/escape-local-other-terminal-lane2-2026-12-10.md); a program with no terminal has
 * none. Device 1 is the own terminal in the session record. */
int mon_local_char_of_terminal(uint8_t* ch) {
    if (mon_session()->terminal_no == 0u) return 0;
    if (mon_get_local_char(1u, ch)) return 1;   /* set by 227B (probe ELOCB) */
    *ch = 0u;
    return 1;
}

bool mon_local_goes_to_handler(uint8_t c) {
    uint8_t local = 0u;
    return mon_get_local_handler_enabled(1) && mon_local_char_of_terminal(&local) && (uint8_t)(c & 0x7F) == local;
}

/* The registers at the handler are those of an ESCAPE into a 300B handler, in every state measured: LOCFB
 * (267B), LOCFC (1B), LOCFD (310B), LOCFF (computing); D and B stay the program's. */
int mon_local_handler_take(MonContext* ctx) {
    if (!mon_get_local_handler_enabled(1)) return 0;
    if (mon_get_escape_local_off(1)) {
        /* Only the LOCAL typed while the program computes was measured after 303B (M2LO, kept until 302B);
         * one typed in a wait (1B, 267B, 310B) while escape and local are off was not. BUGS.md M83. */
        mon_request_halt(ctx, "the LOCAL character typed in a monitor call's wait while 303B had escape and "
                              "local off was not measured");
        return 1;
    }
    const uint16_t at = mon_get_local_handler_address(1);
    ctx->escape_to_handler = 1;
    ctx->escape_p = at;
    ctx->escape_a = 4u;
    ctx->escape_t = 04214u;
    ctx->escape_x = at;
    ctx->escape_l = 0177777u;
    return 1;
}

int mon_console_local_to_handler(MonContext* ctx) {
    if (!mon_get_local_handler_enabled(1)) return 0;
    mon_tin_arrive();
    ConsoleIO* con = mon_session()->console;
    if (!con || !con->peek_char) return 0;
    const int c = con->peek_char(con->context);
    if (c < 0 || !mon_local_goes_to_handler((uint8_t)c)) return 0;
    if (con->read_char) con->read_char(con->context);   /* the LOCAL character is taken */
    return mon_local_handler_take(ctx);
}

/* ESCAPE and LOCAL while the program computes (nd-lang probes EUSLE and LOCFF, lane 2): the program went on
 * at the handler with A 4, T 4214B, X the handler, L 177777B, D its own - as in a wait. With no handler
 * on, nothing is taken here: what an ESCAPE then does to a computing ND-100 program is BUGS.md M82. */
int mon_console_computing_to_handler(MonContext* ctx) {
    /* After 60B 15B set the ESC restart address, an ESCAPE while the program computes restarts it there with the
     * registers of its last 60B call, as in a 1B wait (nd-lang probe MR15E on lane 2, 2026-12-23: a loop with no
     * monitor call, A D T X 1234 2345 3456 4567, came back at RST with 0 6 3 4; BUGS M190). With a 300B handler
     * on as well the order was not measured; the restart is taken first, as in 1B. The ESCAPE is taken; when the
     * host cannot set B the call stops by name (halt_requested) and 1 is given: the host must check it. */
    if (mon_system()->nd500_cpu[0].break_addr != 0u) {
        mon_tin_arrive();
        ConsoleIO* con = mon_session()->console;
        if (con && con->peek_char) {
            const int c = con->peek_char(con->context);
            if (c >= 0 && mon_is_escape_break(1, (uint8_t)c)) {
                if (con->read_char) con->read_char(con->context);   /* the ESCAPE is taken */
                mon_session()->tin_escape_typed_on = false;
                return mon_nd500_escape_break_stop(ctx);
            }
        }
    }
    if (mon_console_escape_to_handler(ctx)) return 1;
    if (mon_get_local_handler_enabled(1) && mon_get_escape_local_off(1)) {
        /* 303B ELOFF has escape and local off: the LOCAL character is taken and kept, the program goes on,
         * and the next 302B goes on at the handler (nd-lang probe M2LO on lane 2, boot 532: the LOCAL typed in
         * a busy loop after 303B; the loop ran to its end, and the handler came at the 302B; BUGS.md M83). */
        mon_tin_arrive();
        ConsoleIO* con = mon_session()->console;
        if (con && con->peek_char) {
            const int c = con->peek_char(con->context);
            if (c >= 0 && mon_local_goes_to_handler((uint8_t)c)) {
                if (con->read_char) con->read_char(con->context);   /* the LOCAL character is taken */
                mon_session()->local_kept = true;
            }
        }
        return 0;
    }
    return mon_console_local_to_handler(ctx);
}

int mon_console_escape_to_handler(MonContext* ctx) {
    if (!mon_get_user_escape_enabled(1)) return 0;
    mon_tin_arrive();
    ConsoleIO* con = mon_session()->console;
    if (!con || !con->peek_char) return 0;
    const int c = con->peek_char(con->context);
    if (c < 0 || !mon_is_escape_break(1, (uint8_t)c)) return 0;
    if (con->read_char) con->read_char(con->context);   /* the ESCAPE is taken */
    mon_session()->tin_escape_typed_on = false;
    return mon_escape_handler_take(ctx);
}

/* ============================================================
 * Queued Console I/O Support
 *
 * Provides a queue-based console for testing and scripted input.
 * Input can be queued with mon_queue_console_input(), and the
 * built-in queued console handlers will be installed automatically.
 * ============================================================ */

/* 4096 was too small for a full interactive session against a full-screen
 * VT100 program (the ND LINKER): its per-keystroke cursor-position/redraw
 * escape sequences blow past 4KB within the first few commands, and writes
 * past the cap were DROPPED SILENTLY (no truncation marker), so callers of
 * mon_get_console_output() were debugging blind past that point without any
 * indication the log was incomplete. Bumped to 1MB (comfortably covers a
 * full multi-command linker session) and a one-time stderr warning was added
 * below so a future overflow is visible instead of silent. */
#define QUEUED_CONSOLE_MAX (1024 * 1024)

static struct {
    char input_buffer[QUEUED_CONSOLE_MAX];
    char output_buffer[QUEUED_CONSOLE_MAX];
    size_t input_read_pos;
    size_t input_write_pos;
    size_t input_count;
    size_t output_len;
} g_queued_console = {0};

static bool queued_console_char_available(void* ctx) {
    (void)ctx;
    return g_queued_console.input_count > 0;
}

static int queued_console_read_char(void* ctx) {
    (void)ctx;
    if (g_queued_console.input_count == 0) {
        return -1;  /* EOF - no input available */
    }
    char ch = g_queued_console.input_buffer[g_queued_console.input_read_pos];
    g_queued_console.input_read_pos = (g_queued_console.input_read_pos + 1) % QUEUED_CONSOLE_MAX;
    g_queued_console.input_count--;
    return (unsigned char)ch;
}

static int queued_console_peek_char(void* ctx) {
    (void)ctx;
    if (g_queued_console.input_count == 0) return -1;
    return (unsigned char)g_queued_console.input_buffer[g_queued_console.input_read_pos];
}

static void queued_console_write_char(void* ctx, int ch) {
    (void)ctx;
    if (g_queued_console.output_len < QUEUED_CONSOLE_MAX - 1) {
        g_queued_console.output_buffer[g_queued_console.output_len++] = (char)ch;
        g_queued_console.output_buffer[g_queued_console.output_len] = '\0';
    } else {
        static int warned = 0;
        if (!warned) {
            fprintf(stderr, "[mon_file_table] WARNING: queued console output buffer "
                             "full (%d bytes) - further output is being DROPPED, not "
                             "captured. mon_get_console_output() is now INCOMPLETE.\n",
                    QUEUED_CONSOLE_MAX);
            warned = 1;
        }
    }
}

/* 13B on the queued console: the queue stands for bytes typed at the terminal (the
 * unit tests, the debugger's input command), so it is emptied. */
static void queued_console_discard_typeahead(void* ctx) {
    (void)ctx;
    g_queued_console.input_read_pos = g_queued_console.input_write_pos;
    g_queued_console.input_count = 0;
}

/* 313B / 66B on the queued console: the queue stands for bytes typed and not read. */
static size_t queued_console_peek_waiting(void* ctx, uint8_t* out, size_t max) {
    (void)ctx;
    size_t pos = g_queued_console.input_read_pos;
    size_t n = g_queued_console.input_count;
    for (size_t i = 0; i < n && i < max; i++) {
        out[i] = (uint8_t)g_queued_console.input_buffer[pos];
        pos = (pos + 1) % QUEUED_CONSOLE_MAX;
    }
    return n;
}

/* Static console structure for queued I/O */
/* The queue stands for keys typed at the terminal (the unit tests, the debugger's input
 * command): its bytes come in through the driver step at once (BUGS.md M36). */
static bool queued_console_is_typed(void* ctx) {
    (void)ctx;
    return true;
}

/* Set by mon_queue_console_hang_up, cleared by mon_clear_console_queue. */
static bool g_queued_console_gone;

static bool queued_console_line_gone(void* ctx) {
    (void)ctx;
    return g_queued_console_gone;
}

void mon_queue_console_hang_up(void) {
    g_queued_console_gone = true;
}

static ConsoleIO g_queued_console_io = {
    .read_char = queued_console_read_char,
    .write_char = queued_console_write_char,
    .char_available = queued_console_char_available,
    .peek_char = queued_console_peek_char,
    .discard_typeahead = queued_console_discard_typeahead,
    .peek_waiting = queued_console_peek_waiting,
    .is_typed = queued_console_is_typed,
    .line_gone = queued_console_line_gone,
    .converts_when_typed = true,
    .context = NULL
};

/* The bytes in the terminal input buffer come first, with the break bit each got when it
 * came in (BUGS.md M36); then the bytes the console still holds (a script's, or an escape
 * character), each through the driver step on a copy of the words. */
int mon_console_count_input(size_t* in_buffer, size_t* until_break) {
    static uint8_t seen[MON_CONSOLE_PEEK_MAX];
    static uint8_t seen_brk[MON_TERM_INPUT_MAX];
    mon_tin_arrive();
    if (!mon_session()->console || !mon_session()->console->peek_waiting) return 0;
    const size_t held = mon_tin_peek(NULL, seen_brk, MON_TERM_INPUT_MAX);
    size_t n = mon_session()->console->peek_waiting(mon_session()->console->context, seen, sizeof seen);
    if (n > sizeof seen) return 0;          /* more than can be looked at: not counted */
    size_t brk = 0;
    for (size_t i = 0; i < held && brk == 0; i++) {
        if (seen_brk[i]) brk = i + 1;       /* through it */
    }
    MonTermFlags f = mon_terminal_flags_get(1u);   /* a copy: the bytes stay unread */
    for (size_t i = 0; i < n && brk == 0; i++) {
        if (mon_terminal_peek_break(&f, 1u, seen[i])) { brk = held + i + 1; break; }  /* through it */
    }
    n += held;
    if (in_buffer) *in_buffer = n;
    if (until_break) *until_break = brk;
    return 1;
}

/* The look-ahead of a whole line, shared by every read that waits for one (1B after an empty
 * wait, 310B): the bytes waiting go through the driver step on a copy of the own terminal's
 * words, as they will when they are read, so a byte the driver drops (echo strategies 3 to 8)
 * does not count and the BRK1 rule (ctrl-O and the others make the next byte break) is kept. */
int mon_console_line_waiting(size_t want) {
    static uint8_t seen[MON_CONSOLE_PEEK_MAX];
    static uint8_t seen_brk[MON_TERM_INPUT_MAX];
    mon_tin_arrive();
    if (!mon_session()->console || !mon_session()->console->peek_waiting) return -1;
    /* The bytes in the terminal input buffer went through the driver step when they came in
     * and are all kept (BUGS.md M36). */
    const size_t held = mon_tin_peek(NULL, seen_brk, MON_TERM_INPUT_MAX);
    size_t kept = 0;
    for (size_t i = 0; i < held; i++) {
        kept++;
        if (seen_brk[i] || (want > 0 && kept >= want)) return 1;
    }
    size_t n = mon_session()->console->peek_waiting(mon_session()->console->context, seen, sizeof seen);
    if (n > sizeof seen) n = sizeof seen;   /* more than can be looked at: the first ones */
    MonTermFlags f = mon_terminal_flags_get(1u);   /* a copy: the bytes stay unread */
    for (size_t i = 0; i < n; i++) {
        const MonTermChar tc = mon_terminal_peek_char(&f, 1u, seen[i]);
        if (tc.drop) continue;
        kept++;
        if (tc.brk || (want > 0 && kept >= want)) return 1;
    }
    /* The buffer nearly full wakes the reader too: after storing a byte that does not break, the
     * driver restarts the waiting program when fewer than 20B places are free (MP-P2-TERM-DRIV
     * 055066B: IF CFREE<20 AND BRECHOFL NBIT 5BREAK GO BFULL). With the 72 places of the own
     * terminal that is at the 57th byte held. Measured on lane 2, nd-lang probe M35G (BUGS.md M35):
     * ten letters at a time, no break character, the waiting 1B returned when the sixth ten came. */
    if (kept > MON_TERM_INPUT_TERMINAL - 020u) return 1;
    mon_session()->console_wait_new = 1;
    return 0;
}

/* Whether a carriage return (with or without the parity bit) is among the bytes waiting, looked
 * at without taking them. For a read that ends at RETURN whatever the program's break table says
 * (50B with X 0 reads the file name that way, nd-lang probe MONQY). */
int mon_console_cr_waiting(void) {
    static uint8_t seen[MON_CONSOLE_PEEK_MAX];
    mon_tin_arrive();
    if (!mon_session()->console || !mon_session()->console->peek_waiting) return -1;
    {
        const size_t held = mon_tin_peek(seen, NULL, sizeof seen);
        for (size_t i = 0; i < held; i++) {
            if ((seen[i] & 0x7Fu) == 015u) return 1;
        }
    }
    size_t n = mon_session()->console->peek_waiting(mon_session()->console->context, seen, sizeof seen);
    if (n > sizeof seen) n = sizeof seen;
    for (size_t i = 0; i < n; i++) {
        if ((seen[i] & 0x7Fu) == 015u) return 1;
    }
    mon_session()->console_wait_new = 1;
    return 0;
}

void mon_console_read_wait_mark(uint32_t at) {
    mon_session()->read_wait_on = true;
    mon_session()->read_wait_at = at;
}

int mon_console_read_waited(uint32_t at) {
    return mon_session()->read_wait_on && mon_session()->read_wait_at == at;
}

void mon_console_read_wait_clear(void) {
    mon_session()->read_wait_on = false;
    mon_session()->read_wait_at = 0;
    mon_session()->part_line_on = false;
    mon_session()->part_line_at = 0;
}

void mon_queue_console_input(const char* input) {
    if (!input) return;

    /* Queue each character */
    while (*input && g_queued_console.input_count < QUEUED_CONSOLE_MAX) {
        /* queued is typed: a capital letter now (ConsoleIO.converts_when_typed) */
        g_queued_console.input_buffer[g_queued_console.input_write_pos] =
            (char)mon_terminal_in_byte(mon_session(), (uint8_t)*input++);
        g_queued_console.input_write_pos = (g_queued_console.input_write_pos + 1) % QUEUED_CONSOLE_MAX;
        g_queued_console.input_count++;
    }

    /* Install queued console if not already set */
    if (mon_session()->console != &g_queued_console_io) {
        mon_session()->console = &g_queued_console_io;
    }
}

void mon_clear_console_queue(void) {
    memset(&g_queued_console, 0, sizeof(g_queued_console));
    mon_tin_discard();   /* the queued bytes that came in are typed bytes too */
    g_queued_console_gone = false;   /* a new line */
    if (mon_session()->console == &g_queued_console_io) {
        mon_session()->tin_line_dead = false;
        mon_driver_echo_set(mon_session(), false);   /* 5ECHO starts off (mon_session.h) */
    }
}

const char* mon_get_console_output(void) {
    return g_queued_console.output_buffer;
}

size_t mon_get_console_output_len(void) {
    return g_queued_console.output_len;
}

size_t mon_get_console_input_remaining(void) {
    /* The queued bytes that came in through the terminal driver (BUGS.md M36) are still
     * typed and not read. */
    const size_t in = (mon_session()->console == &g_queued_console_io) ? mon_tin_count() : 0u;
    return g_queued_console.input_count + in;
}

/* Bytes from the read position up to and including the first break character of
 * the own terminal's break table (SetBreak 4B; mon_is_break_char), or 0 if no break
 * character is queued. This is the SINTRAN "NoUntilBreak" value reported by 313B
 * IBRISZ. Measured under SINTRAN III (nd-lang probe MC26): with no SetBreak every
 * character breaks, so "QW" gives 1; with strategy 1, "AB<CR>C" gives 3. Returns 0
 * for an empty buffer - also the value for the live interactive console, where
 * nothing is queued (input is read char by char). */
size_t mon_get_console_input_until_break(void) {
    size_t pos = g_queued_console.input_read_pos;
    MonTermFlags f = mon_terminal_flags_get(1u);   /* a copy: the bytes stay unread */
    for (size_t i = 0; i < g_queued_console.input_count; i++) {
        uint8_t c = (uint8_t)g_queued_console.input_buffer[pos];
        if (mon_terminal_peek_break(&f, 1u, c)) return i + 1;   /* through the break char */
        pos = (pos + 1) % QUEUED_CONSOLE_MAX;
    }
    return 0;   /* no break character in the buffer */
}

/* ============================================================
 * Standard I/O Console
 *
 * Uses stdin/stdout for interactive console mode.
 * Call mon_install_stdio_console() to enable.
 * Sets terminal to raw mode for proper character-by-character I/O.
 * ============================================================ */

#include <signal.h>

/* Raw-mode console handling is the one part of this file that has no portable
 * spelling: <termios.h>, <sys/select.h> and STDIN_FILENO simply do not exist in
 * the Win32 headers. Everything below is written twice - termios + select() for
 * POSIX, GetConsoleMode + the console input queue for Windows - behind the same
 * handful of helpers, so the ConsoleIO callbacks further down stay single. */
#ifdef _WIN32
#  include <windows.h>
#  include <io.h>          /* _read, _write, _isatty */
   /* Win32 has no fd constants; the CRT fd numbers are fixed and universal. */
#  define TTY_IN_FD  0
#  define TTY_OUT_FD 1
   /* Windows 10 (1511) and later. Defined here so an older MinGW still builds;
    * the value is fixed by the API. Without VT input, function keys arrive as
    * key records carrying no character and a plain read() never sees them. */
#  ifndef ENABLE_VIRTUAL_TERMINAL_INPUT
#    define ENABLE_VIRTUAL_TERMINAL_INPUT 0x0200
#  endif
static DWORD g_orig_console_mode;
#else
#  include <unistd.h>
#  include <sys/select.h>
#  include <termios.h>
#  define TTY_IN_FD  STDIN_FILENO
#  define TTY_OUT_FD STDOUT_FILENO
static struct termios g_orig_termios;
#endif

static bool g_termios_saved = false;

/* Read/write raw bytes on the standard streams. Deliberately not stdio: a FILE*
 * would re-introduce the line buffering raw mode has just removed. */
#ifdef _WIN32
#  define tty_read(fd, buf, n)  _read((fd), (buf), (unsigned int)(n))
#  define tty_write(fd, buf, n) _write((fd), (buf), (unsigned int)(n))
#  define tty_isatty(fd)        _isatty(fd)
#else
#  define tty_read(fd, buf, n)  read((fd), (buf), (size_t)(n))
#  define tty_write(fd, buf, n) write((fd), (buf), (size_t)(n))
#  define tty_isatty(fd)        isatty(fd)
#endif

static void stdio_restore_terminal(void) {
    if (g_termios_saved) {
#ifdef _WIN32
        SetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), g_orig_console_mode);
#else
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &g_orig_termios);
#endif
        g_termios_saved = false;
    }
}

/* A signal that asks the host to end (SIGHUP, SIGINT, SIGTERM): the flag for a host that looks
 * at it, else the signal's default way (mon_console_stop_flag). Only async-signal-safe calls
 * (tcsetattr, signal, raise); no exit, so no atexit function runs in the middle of a call. */
static volatile int s_stop_flag;
static volatile sig_atomic_t s_stop_looked_at;

volatile int* mon_console_stop_flag(void) {
    s_stop_looked_at = 1;
    return &s_stop_flag;
}

static void stdio_signal_handler(int sig) {
    const int saved_errno = errno;   /* tcsetattr and signal may set it; the code the signal came in must not see it */
    if (s_stop_looked_at && s_stop_flag == 0) {
        s_stop_flag = 1;   /* not the signal: 2 asks a run library for a dump */
#ifdef _WIN32
        signal(sig, stdio_signal_handler);   /* Windows takes the handler off at each signal */
#endif
        return;
    }
    stdio_restore_terminal();
    signal(sig, SIG_DFL);
    raise(sig);
    errno = saved_errno;
}

/* Sets the handler unless the host has set one of its own. No SA_RESTART: a read that waits ends. */
static void stdio_set_stop_handler(int sig) {
#ifdef _WIN32
    void (*before)(int) = signal(sig, stdio_signal_handler);
    if (before != SIG_DFL && before != SIG_ERR) signal(sig, before);
#else
    struct sigaction before;
    if (sigaction(sig, NULL, &before) != 0 || before.sa_handler != SIG_DFL) return;
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = stdio_signal_handler;
    (void)sigaction(sig, &sa, NULL);
#endif
}

/* A crash (SIGSEGV, SIGABRT, ...): the terminal is put back, then the signal does what it
 * does by default, so the crash is still reported and a core still written. */
static void stdio_crash_handler(int sig) {
    stdio_restore_terminal();
    signal(sig, SIG_DFL);
    raise(sig);
}

/* The handlers that put the terminal back, set once however often the console is installed. */
static void stdio_set_restore_handlers(void) {
    static bool done = false;
    if (done) return;
    done = true;
    atexit(stdio_restore_terminal);
    stdio_set_stop_handler(SIGINT);
    stdio_set_stop_handler(SIGTERM);
    signal(SIGSEGV, stdio_crash_handler);
    signal(SIGABRT, stdio_crash_handler);
    signal(SIGFPE, stdio_crash_handler);
    signal(SIGILL, stdio_crash_handler);
#ifndef _WIN32
    stdio_set_stop_handler(SIGHUP);
    signal(SIGQUIT, stdio_crash_handler);
    signal(SIGBUS, stdio_crash_handler);
#endif
}

static void stdio_setup_terminal(void) {
    /* Already raw: the saved settings are the ones from before, keep them (saving
     * again would save the raw settings as the ones to go back to). */
    if (g_termios_saved) return;
    if (!tty_isatty(TTY_IN_FD)) {
        return;  /* Not a terminal, skip raw mode */
    }

#ifdef _WIN32
    {
        HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
        DWORD mode;
        if (!GetConsoleMode(h, &mode)) return;   /* redirected, not a console */
        g_orig_console_mode = mode;
        g_termios_saved = true;
        stdio_set_restore_handlers();

        /* ENABLE_LINE_INPUT is the console's own line editor - with it set,
         * nothing arrives until Enter. ENABLE_ECHO_INPUT is the local echo the
         * emulated system is responsible for. Clearing both is exactly what
         * clearing ICANON and ECHO does on POSIX. VT input on top so function
         * and cursor keys turn into the escape sequences a terminal sends. */
        mode &= ~(DWORD)(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT);
        mode |=  (DWORD)ENABLE_VIRTUAL_TERMINAL_INPUT;
        SetConsoleMode(h, mode);
    }
#else
    if (tcgetattr(STDIN_FILENO, &g_orig_termios) == 0) {
        g_termios_saved = true;
        stdio_set_restore_handlers();

        struct termios raw = g_orig_termios;
        /* Disable canonical mode and local echo */
        raw.c_lflag &= ~(ICANON | ECHO);
        /* Read returns after 1 char, no timeout */
        raw.c_cc[VMIN] = 1;
        raw.c_cc[VTIME] = 0;
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);
    }
#endif
}

/* Read-ahead buffer for stdio. A byte can only be looked at on standard input by
 * reading it from the operating system, so every byte read early - by peek_char
 * (the async ESCAPE poll) or by peek_waiting (313B, 66B) - is kept here, AFTER the
 * LF->CR translation, and read_char returns these first, oldest first.
 * MON_STDIO_AHEAD_MAX bounds how many bytes 313B and 66B can see waiting; how big
 * SINTRAN III's own terminal input buffer is was not measured (BUGS.md M7). */

static void stdio_ahead_push(unsigned char c) {
    mon_session()->stdio_ahead[(mon_session()->stdio_ahead_head + mon_session()->stdio_ahead_count) % MON_STDIO_AHEAD_MAX] = c;
    mon_session()->stdio_ahead_count++;
}

static int stdio_ahead_pop(void) {
    if (mon_session()->stdio_ahead_count == 0) return -1;
    int c = mon_session()->stdio_ahead[mon_session()->stdio_ahead_head];
    mon_session()->stdio_ahead_head = (mon_session()->stdio_ahead_head + 1) % MON_STDIO_AHEAD_MAX;
    mon_session()->stdio_ahead_count--;
    return c;
}

/* Does the operating system have a byte for standard input now (never waits)?
 * At the end of a pipe or a file this is true as well: a read does not wait, it
 * gives 0 bytes. */
static bool stdio_os_ready(void) {
#ifdef _WIN32
    {
        /* No select() for non-sockets on Windows, so ask each kind of handle
         * the way it can actually be asked. */
        HANDLE h = (HANDLE)_get_osfhandle(TTY_IN_FD);
        DWORD  n = 0;
        if (h == INVALID_HANDLE_VALUE) return false;

        switch (GetFileType(h)) {
        case FILE_TYPE_CHAR: {
            /* A console. The queue also holds key-UP and focus records, which
             * produce no byte - counting those as "available" would send the
             * caller into a read() that blocks.
             *
             * Any key-down counts EXCEPT a bare modifier. Testing
             * uChar.AsciiChar != 0 instead looks right and is not: in
             * virtual-terminal input mode the function and cursor keys carry no
             * character in the record but DO produce an ANSI escape sequence
             * for the following read, so that test rejected exactly the keys
             * that need to get through. */
            INPUT_RECORD recs[32];
            DWORD got = 0, i;
            if (!PeekConsoleInput(h, recs, (DWORD)(sizeof recs / sizeof recs[0]), &got))
                return false;
            for (i = 0; i < got; i++) {
                if (recs[i].EventType != KEY_EVENT) continue;
                if (!recs[i].Event.KeyEvent.bKeyDown) continue;
                switch (recs[i].Event.KeyEvent.wVirtualKeyCode) {
                    case VK_SHIFT: case VK_LSHIFT: case VK_RSHIFT:
                    case VK_CONTROL: case VK_LCONTROL: case VK_RCONTROL:
                    case VK_MENU: case VK_LMENU: case VK_RMENU:
                    case VK_LWIN: case VK_RWIN: case VK_APPS:
                    case VK_CAPITAL: case VK_NUMLOCK: case VK_SCROLL:
                        continue;           /* produces no bytes on its own */
                    default:
                        return true;
                }
            }
            return false;
        }
        case FILE_TYPE_PIPE:
            /* PeekNamedPipe works on anonymous pipes too. It fails once the
             * write end is closed, which is EOF - report "available" so the
             * caller reads, gets 0 bytes and handles the EOF itself. */
            if (!PeekNamedPipe(h, NULL, 0, NULL, &n, NULL)) return true;
            return n > 0;
        default:
            /* A regular file is always readable until it hits EOF, exactly
             * what select() reports for one. */
            return true;
        }
    }
#else
    /* Use select() to check if stdin has data available */
    fd_set fds;
    struct timeval tv = {0, 0};  /* No wait */
    FD_ZERO(&fds);
    FD_SET(STDIN_FILENO, &fds);
    return select(STDIN_FILENO + 1, &fds, NULL, NULL, &tv) > 0;
#endif
}

/* Read one byte the operating system has now into the read-ahead buffer. Returns 1
 * when a byte was added, 0 when none is there now, the buffer is full, or the input
 * has ended (mon_session()->stdio_eof is then set). Never waits. */
static int stdio_read_ahead_one(void) {
    if (mon_session()->stdio_eof || mon_session()->stdio_ahead_count >= MON_STDIO_AHEAD_MAX) return 0;
    if (!stdio_os_ready()) return 0;
    unsigned char ch;
    if (tty_read(TTY_IN_FD, &ch, 1) != 1) { mon_session()->stdio_eof = true; return 0; }
    if (ch == '\n') ch = '\r';   /* the translation read_char applies */
    /* taken from the operating system: the nearest ndmonlib comes to when it was typed */
    stdio_ahead_push(mon_terminal_in_byte(mon_session(), ch));
    return 1;
}

static bool stdio_char_available(void* ctx) {
    (void)ctx;
    if (mon_session()->stdio_ahead_count > 0) return true;
    if (mon_session()->stdio_eof) return true;   /* a read does not wait: it gives EOF */
    return stdio_os_ready();
}

/* 313B / 66B: take everything the operating system has now into the read-ahead
 * buffer, then show it. For a pipe that is what the writer has written so far, for
 * a file the rest of the file, for a terminal the keys pressed and not read. */
static size_t stdio_peek_waiting(void* ctx, uint8_t* out, size_t max) {
    (void)ctx;
    while (stdio_read_ahead_one()) { }
    size_t pos = mon_session()->stdio_ahead_head;
    for (size_t i = 0; i < mon_session()->stdio_ahead_count && i < max; i++) {
        out[i] = mon_session()->stdio_ahead[pos];
        pos = (pos + 1) % MON_STDIO_AHEAD_MAX;
    }
    return mon_session()->stdio_ahead_count;
}

static int stdio_wait_os_byte(void);

static int stdio_wait_for_input(void* ctx) {
    (void)ctx;
    /* Block until stdin has data (real interactive terminal wait). A NULL
     * timeout makes select() wait indefinitely. Returns 0 on error/EOF. */
    if (mon_session()->stdio_ahead_count > 0) return 1;   /* already hold a byte read early */
    return stdio_wait_os_byte();
}

/* A read waiting for a whole line (mon_console_line_waiting): the bytes held are already
 * seen, so wait for the operating system to give one more. */
static int stdio_wait_for_new_input(void* ctx) {
    (void)ctx;
    if (mon_session()->stdio_ahead_count >= MON_STDIO_AHEAD_MAX) return 1;   /* nothing more fits: read them */
    return stdio_wait_os_byte();
}

/* Wait for one byte from the operating system and keep it in the read-ahead buffer.
 * Returns 1 when a byte came, 0 at the end of the input or on an error. */
static int stdio_wait_os_byte(void) {
    if (mon_session()->stdio_eof) return 0;
#ifndef _WIN32
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(STDIN_FILENO, &fds);
    int r = select(STDIN_FILENO + 1, &fds, NULL, NULL, NULL);
    if (r <= 0) return 0;
#endif
    /* On Windows the select() above is skipped entirely: a blocking read of one
     * byte IS the wait, and it collapses into the same peek-one-byte step the
     * POSIX path takes next anyway. The EOF reasoning below applies identically
     * - a read of 0 bytes is the end of input, not a readable byte. */
    /* select() reports a CLOSED pipe (EOF) as "readable" too - returning 1 here
     * would make a batch caller resume, re-read EOF, suspend, and spin forever
     * (the measured NC/linker hang at end-of-input). PEEK one byte to tell real
     * data from EOF: read()==0 is genuine EOF -> return 0 so the run loop breaks
     * and the program terminates. A real byte is stashed in the one-byte
     * pushback (LF->CR translated, matching stdio_read_char) so it is not lost. */
    unsigned char ch;
    int n = (int)tty_read(TTY_IN_FD, &ch, 1);
    if (n <= 0) { mon_session()->stdio_eof = true; return 0; }   /* EOF or error - stop the run */
    if (ch == '\n') ch = '\r';
    stdio_ahead_push(ch);
    return 1;
}

static int stdio_read_char(void* ctx) {
    (void)ctx;
    /* Bytes read early (the ESCAPE poll, 313B, 66B) come first, already
     * translated, so no double LF->CR translation. */
    if (mon_session()->stdio_ahead_count > 0) return stdio_ahead_pop();
    if (mon_session()->stdio_eof) return EOF;
    unsigned char ch;
    if (tty_read(TTY_IN_FD, &ch, 1) == 1) {
        /* Translate Unix LF (Enter key) to CR for SINTRAN */
        if (ch == '\n') {
            ch = '\r';
        }
        return mon_terminal_in_byte(mon_session(), ch);   /* converts_when_typed */
    }
    mon_session()->stdio_eof = true;
    return EOF;
}

static int stdio_peek_char(void* ctx) {
    (void)ctx;
    if (mon_session()->stdio_ahead_count == 0 && !stdio_read_ahead_one()) return -1;
    return mon_session()->stdio_ahead[mon_session()->stdio_ahead_head];
}

static void stdio_write_char(void* ctx, int ch) {
    (void)ctx;
    unsigned char c = (unsigned char)ch;

    /* Drop NUL (0x00). SINTRAN/VT100 programs emit NUL as fill/timing padding
     * after a clear-screen (real terminals ignore it). Some terminal emulators
     * instead advance the cursor or print a glyph for NUL, which shifts the
     * whole screen one column and corrupts the layout. It carries no display
     * meaning, so never forward it. */
    if (c == 0x00) return;

    /* Write the byte VERBATIM - the real SINTRAN terminal driver does not
     * expand a bare CR into CR+LF on output. The Monitor Calls manual
     * (ND-860228.2 EN) shows every language example emitting a newline as
     * TWO explicit OutByte calls, CR (13) then LF (10):
     *     OutByte(FileNo, 13);   (* Out carriage return *)
     *     OutByte(FileNo, 10);   (* Out line feed *)
     * A well-behaved program (NC, CAT) sends its own LF; a full-screen VT100
     * program (LINKER, CONVERT-DOMAIN) sends a bare CR to return to column 1
     * of the SAME line and positions rows with absolute ESC[r;cH. Injecting an
     * LF after CR scrolled the screen and corrupted those cursor-addressed
     * forms - the "odd characters" symptom. Emulate the driver: pass through.
     *
     * The return value is deliberately discarded (and cast to void to say so):
     * there is nothing useful to do about a failed write to the console, and
     * glibc marks write() warn_unused_result. */
    (void)!tty_write(TTY_OUT_FD, &c, 1);
}

/* 13B ClearInBuffer: when standard input is a terminal, the keys pressed and not yet
 * read are thrown away, with the byte peek_char held. When it is a pipe or a file the
 * bytes are a script's next lines and stay (mon_file_table.h, discard_typeahead). */
static void stdio_discard_typeahead(void* ctx) {
    (void)ctx;
    if (!tty_isatty(TTY_IN_FD)) return;
    do {
        mon_session()->stdio_ahead_head = 0;
        mon_session()->stdio_ahead_count = 0;
    } while (stdio_read_ahead_one());   /* drop each key that is there now */
    mon_session()->stdio_ahead_count = 0;
}

/* Standard input that is a terminal is typed; a pipe or a file is a script (BUGS.md M36). */
static bool stdio_is_typed(void* ctx) {
    (void)ctx;
    return tty_isatty(TTY_IN_FD) != 0;
}

static ConsoleIO g_stdio_console = {
    .read_char = stdio_read_char,
    .write_char = stdio_write_char,
    .char_available = stdio_char_available,
    .wait_for_input = stdio_wait_for_input,
    .peek_char = stdio_peek_char,
    .discard_typeahead = stdio_discard_typeahead,
    .peek_waiting = stdio_peek_waiting,
    .wait_for_new_input = stdio_wait_for_new_input,
    .is_typed = stdio_is_typed,
    .converts_when_typed = true,
    .context = NULL
};

void mon_install_stdio_console(void) {
    stdio_setup_terminal();
    mon_file_table_set_console(&g_stdio_console);
}

void mon_console_stdio_restore(void) {
    stdio_restore_terminal();
}

int mon_console_take_pushback(void) {
    /* Only the stdio console holds a pushback byte: its peek has to read from the
     * OS to see the next byte, so a peeked byte lives here until someone reads
     * it. Every other console (mode script, queued, telnet) peeks without
     * consuming from its own buffer, so there is nothing to hand back.
     *
     * Why this exists: mon_console_poll_user_break() peeks on every run-loop
     * tick to spot an asynchronous ESCAPE. When the byte is NOT an escape it is
     * deliberately left "for the program" - but if the program never reads it
     * and then exits, the byte is stranded in here, and a host front-end that
     * reads its next command line straight from stdin (readline/fgets) starts
     * one byte late. That is exactly how @CPU-STAT followed by FILES executed
     * "ILES": CPU-STAT issues no input call at all, so the F sat here. */
    /* Bytes in the terminal input buffer (BUGS.md M36) are older than the read-ahead. */
    {
        const int b = mon_tin_pop_raw();
        if (b >= 0) return b;
    }
    if (mon_session()->console != &g_stdio_console) return -1;
    return stdio_ahead_pop();
}

size_t mon_console_take_readahead(char* out, size_t max) {
    size_t n = 0;
    /* Bytes in the terminal input buffer (BUGS.md M36) first: they came in before the
     * read-ahead. They are taken unread, with no echo: the host's next reader echoes them when it
     * reads them (mon_tin_pop_unread). A byte the driver echoed when it came in was echoed then. */
    while (n < max) {
        const int b = mon_tin_pop_unread();
        if (b < 0) break;
        out[n++] = (char)b;
    }
    if (mon_session()->console != &g_stdio_console) return n;
    while (n < max && mon_session()->stdio_ahead_count > 0) out[n++] = (char)stdio_ahead_pop();
    return n;
}

size_t mon_console_give_back_readahead(const char* in, size_t n) {
    if (mon_session()->console != &g_stdio_console || !in) return 0;
    size_t room = MON_STDIO_AHEAD_MAX - mon_session()->stdio_ahead_count;
    if (n > room) n = room;
    /* in front of what is held now, last byte first, so the order stays as given */
    for (size_t i = n; i > 0; i--) {
        mon_session()->stdio_ahead_head =
            (mon_session()->stdio_ahead_head + MON_STDIO_AHEAD_MAX - 1) % MON_STDIO_AHEAD_MAX;
        mon_session()->stdio_ahead[mon_session()->stdio_ahead_head] = (unsigned char)in[i - 1];
        mon_session()->stdio_ahead_count++;
    }
    return n;
}
/* ============================================================
 * Host Path Utilities
 * ============================================================ */

void mon_build_host_path(const char* filename, char* host_path, size_t max_len) {
    /* SINTRAN uses : as extension separator, host uses .
     * Convert FILENAME:EXT to FILENAME.EXT
     */
    const char* colon = strrchr(filename, ':');
    const char* dot = strrchr(filename, '.');

    if (colon) {
        /* Has SINTRAN extension - convert : to . */
        size_t base_len = colon - filename;
        if (base_len >= max_len - 1) base_len = max_len - 2;
        memcpy(host_path, filename, base_len);
        host_path[base_len] = '.';
        strncpy(host_path + base_len + 1, colon + 1, max_len - base_len - 2);
        host_path[max_len - 1] = '\0';
    } else if (dot) {
        /* Already has . extension */
        snprintf(host_path, max_len, "%s", filename);
    } else {
        /* No extension - add .dat */
        snprintf(host_path, max_len, "%s.dat", filename);
    }
}

/* ============================================================
 * Command Buffer Support (MON 12B SETCM)
 *
 * THREAD SAFETY: These functions use static global state without
 * mutex protection. External synchronization required if accessed
 * from multiple threads.
 * ============================================================ */


const char* mon_get_command_buffer(void) {
    return mon_session()->command_buffer;
}

int mon_read_command_buffer_char(void) {
    int len = (int)strlen(mon_session()->command_buffer);

    if (mon_session()->command_buffer_pos < len) {
        return (unsigned char)mon_session()->command_buffer[mon_session()->command_buffer_pos++];
    }

    /* Device 0 = the SINTRAN command buffer = the INVOCATION command line, which
     * is ALWAYS terminated by CR (015B / 0x0D). Byte-proven in the L07 command
     * processor: at the 47B source marker it substitutes CR (050773: SAA 15 ->
     * SBYT) and resets the byte pointer, so the buffer a program reads via 1B INBT
     * ends in CR - never 47B, never raw EOF. A program launched with no arguments
     * still reads a lone CR.
     *
     * So once the stored bytes are exhausted, deliver exactly one CR if the line
     * did not already end in one, THEN signal end-of-line. Returning raw EOF here
     * instead made the ND linker busy-spin (measured: 20,088 consecutive 1B INBT
     * retries at PC=0xB004E759); delivering the CR lets it complete its line and
     * proceed - verified: the linker reads the CR once and never reads device 0
     * again. The end-of-line (-1) is only reached if a program reads PAST the CR,
     * which the linker does not; what a real device-0 read returns after the CR is
     * unproven (the caller treats -1 as "suspend"). */
    if (mon_session()->command_buffer_pos == len && (len == 0 || mon_session()->command_buffer[len - 1] != '\r')) {
        mon_session()->command_buffer_pos++;   /* consume the synthetic terminating CR */
        return '\r';
    }
    return -1;  /* end of line (CR already delivered) */
}

void mon_end_command_buffer(void) {
    mon_session()->command_buffer[0] = '\0';
    mon_session()->command_buffer_pos = 1;   /* past the CR: mon_read_command_buffer_char gives -1 */
}

void mon_reset_command_buffer_pos(void) {
    mon_session()->command_buffer_pos = 0;
}

void mon_set_command_buffer(const char* command) {
    if (command) {
        /* a longer line keeps its first MON_COMMAND_BUFFER - 1 bytes */
        char* buf = mon_session()->command_buffer;
        const size_t n = strnlen(command, sizeof(mon_session()->command_buffer) - 1u);
        memcpy(buf, command, n);
        buf[n] = '\0';
    } else {
        mon_session()->command_buffer[0] = '\0';
    }
    mon_session()->command_buffer_pos = 0;
}

/* ============================================================
 * Scratch File Support
 * ============================================================ */

#include "mon_path.h"
#include "mon_config.h"
#include <sys/stat.h>
#include <time.h>

#ifdef _WIN32
#include <io.h>
#define unlink _unlink
#else
#include <unistd.h>
#endif

static int g_cleanup_registered = 0;

/*
 * Convert Unix timestamp to ND date format (packed 32-bit)
 *
 * ND Date Format:
 *   Bits 31-26 (6 bits): Year offset from 1950, its low 6 bits (1950-2013 read back as they were)
 *   Bits 25-22 (4 bits): Month (1-12)
 *   Bits 21-17 (5 bits): Day of month (1-31)
 *   Bits 16-12 (5 bits): Hour (0-23)
 *   Bits 11-6  (6 bits): Minute (0-59)
 *   Bits 5-0   (6 bits): Second (0-59)
 */
static uint32_t unix_to_nd_date(time_t t) {
    /* In deterministic (pinned-clock) mode all object-entry dates report the
     * agreed fixed UTC instant, so ROBJE (41B) is bit-reproducible regardless
     * of the host filesystem timestamps. */
    if (mon_clock_is_deterministic()) {
        t = mon_clock_now();
    }
    if (t == 0) return 0;

    struct tm tm_storage;
    struct tm* tm = mon_date_host_to_sintran(t, &tm_storage);
    if (!tm) return 0;

    /* The year is already SINTRAN's (mon_date_host_to_sintran), the one rule for every date
     * ndmonlib hands out. SINTRAN III packs the file date the same way
     * from the 113B clock: year minus 1950 (003636B), then shifted left 26 places through AD,
     * so only its low 6 bits are kept and nothing is checked (006-S3FS at 034335B..034360B,
     * nd-lang docs/measurements/sintran-date-window-2026-12-01.md). The mask below does the same. */
    int year = tm->tm_year + 1900;

    /* Every field is shifted as uint32_t: a year offset of 32 or more shifted 26 places
     * as an int does not fit in the int (undefined behaviour; UBSan stopped the tests at
     * the year offset 56, 2006). */
    uint32_t nd_date = 0;
    nd_date |= ((uint32_t)(year - 1950) & 0x3Fu) << 26;   /* Year offset (6 bits) */
    nd_date |= ((uint32_t)(tm->tm_mon + 1) & 0x0Fu) << 22; /* Month 1-12 (4 bits) */
    nd_date |= ((uint32_t)tm->tm_mday & 0x1Fu) << 17;      /* Day (5 bits) */
    nd_date |= ((uint32_t)tm->tm_hour & 0x1Fu) << 12;      /* Hour (5 bits) */
    nd_date |= ((uint32_t)tm->tm_min & 0x3Fu) << 6;        /* Minute (6 bits) */
    nd_date |= ((uint32_t)tm->tm_sec & 0x3Fu);             /* Second (6 bits) */

    return nd_date;
}

uint32_t mon_nd_date_of(time_t t) {
    return unix_to_nd_date(t);
}

void mon_nd_date_unpack(uint32_t word, MonNdDate* out) {
    out->year = 1950 + (int)((word >> 26) & 0x3Fu);
    out->month = (int)((word >> 22) & 0x0Fu);
    out->day = (int)((word >> 17) & 0x1Fu);
    out->hour = (int)((word >> 12) & 0x1Fu);
    out->minute = (int)((word >> 6) & 0x3Fu);
    out->second = (int)(word & 0x3Fu);
}

/* 1 when the host serves the file's pages from a disc entry (MON_XAT_DISC_PAGES_KEY, a file on a mounted disc),
 * with *pages; 0 when not; -1 with why set. A disc keeps the pages itself, and its entry has no place for
 * ndmon.no_page_yet (sintranx sx_discs.c refuses such a key), so that mark is never written for such a file. */
static int disc_pages(const char *host_path, uint32_t *pages, char *why, size_t why_max)
{
    return mon_xat_get_u32(host_path, MON_XAT_DISC_PAGES_KEY, pages, why, why_max);
}

/* Sets ndmon.no_page_yet unless the file is on a disc (disc_pages). 0, or -1 with why set. */
static int set_no_page_yet(const char *host_path, int value, char *why, size_t why_max)
{
    uint32_t pages = 0;
    const int d = disc_pages(host_path, &pages, why, why_max);
    if (d < 0)
        return -1;
    if (d == 1)
        return 0;
    return mon_xat_set_bool(host_path, MON_XAT_NO_PAGE_YET_KEY, value, why, why_max) != 0 ? -1 : 0;
}

/* The keys of a file just made. CREATE-FILE gave OPENED 0 TIMES, CREATED with the clock's time,
 * and neither other date (nd-lang docs/measurements/sintran-commands-2026-12-02.md section 5,
 * run r1: NEW0:DATA and CONT:DATA). */
static int file_dates_new(const char* host_path, char* why, size_t why_max) {
    if (mon_xat_set_u32(host_path, MON_XAT_DATE_CREATED_KEY, unix_to_nd_date(mon_clock_now()), why,
                        why_max) != 0 ||
        mon_xat_set_u32(host_path, MON_XAT_LAST_READ_KEY, 0u, why, why_max) != 0 ||
        mon_xat_set_u32(host_path, MON_XAT_LAST_WRITE_KEY, 0u, why, why_max) != 0)
        return -1;
    if (mon_xat_set_u32(host_path, MON_XAT_OPEN_COUNT_KEY, 0u, why, why_max) != 0 ||
        /* The PC time of the making from the same clock as CREATED: the pinned instant when the clock is
         * pinned (owner's decision 2026-12-19, sintranx BUGS S111: a disc keeps no PC times, it turns this
         * one into its created date, which must not be the real clock's while SINTRAN's dates are pinned) */
        mon_xat_set_time(host_path, MON_XAT_HOST_CREATED_KEY, (int64_t)mon_clock_now(), why,
                         why_max) != 0 ||
        mon_xat_set_time(host_path, MON_XAT_HOST_WRITTEN_KEY, 0, why, why_max) != 0 ||
        set_no_page_yet(host_path, 1, why, why_max) != 0)
        return -1;
    return mon_xat_host_kept(host_path, why, why_max);
}

/* Before an open counts (owner's decision 2026-12-02, sintranx src/docs/analysis-sintran-dates.md
 * section 6). A file put in by hand, with none of the four keys, gets them here: created and
 * written from the host's modification time (the host keeps no creation time), read 0, count 0.
 * A file with some of them (off a pack) keeps those and gets the dates it lacks the same way; a
 * missing count stays unknown. The true host time is kept beside, and a host time later than the
 * one kept is an edit on the host, which counts as a write - but not while a program has the file
 * open for writing: those are its own bytes, kept at its close. */
/* file_dates_sync with the side-file lock held over all its reads and writes (mon_xat_lock): two processes that
 * open the same file are both counted (nd-lang BUGS B39). */
static int file_dates_sync_locked(const char* host_path, char* why, size_t why_max);
static int file_dates_sync(const char* host_path, char* why, size_t why_max) {
    if (mon_xat_lock(host_path, why, why_max) != 0) return -1;
    const int rc = file_dates_sync_locked(host_path, why, why_max);
    mon_xat_unlock();
    return rc;
}

static int file_dates_sync_locked(const char* host_path, char* why, size_t why_max) {
    uint32_t created = 0, read = 0, written = 0, count = 0;
    int64_t mtime = 0, kept = 0;
    const int c = mon_xat_get_u32(host_path, MON_XAT_DATE_CREATED_KEY, &created, why, why_max);
    const int r = mon_xat_get_u32(host_path, MON_XAT_LAST_READ_KEY, &read, why, why_max);
    const int w = mon_xat_get_u32(host_path, MON_XAT_LAST_WRITE_KEY, &written, why, why_max);
    const int n = mon_xat_get_u32(host_path, MON_XAT_OPEN_COUNT_KEY, &count, why, why_max);
    const int k = mon_xat_get_time(host_path, MON_XAT_HOST_WRITTEN_KEY, &kept, why, why_max);
    if (c < 0 || r < 0 || w < 0 || n < 0 || k < 0) return -1;
    if (mon_xat_host_mtime(host_path, &mtime) != 0) {
        snprintf(why, why_max, "the host gives no time of %s", host_path);
        return -1;
    }
    const uint32_t date = unix_to_nd_date((time_t)mtime);
    if (!c && !r && !w && !n &&
        (mon_xat_set_u32(host_path, MON_XAT_OPEN_COUNT_KEY, 0u, why, why_max) != 0 ||
         mon_xat_set_time(host_path, MON_XAT_HOST_CREATED_KEY, mtime, why, why_max) != 0))
        return -1;
    if (!c && mon_xat_set_u32(host_path, MON_XAT_DATE_CREATED_KEY, date, why, why_max) != 0) return -1;
    if (!r && mon_xat_set_u32(host_path, MON_XAT_LAST_READ_KEY, 0u, why, why_max) != 0) return -1;
    if (!w && mon_xat_set_u32(host_path, MON_XAT_LAST_WRITE_KEY, date, why, why_max) != 0) return -1;
    if (!k) return mon_xat_set_time(host_path, MON_XAT_HOST_WRITTEN_KEY, mtime, why, why_max);
    if (mtime <= kept || file_is_open_for_write(host_path)) return 0;
    if (mon_xat_set_u32(host_path, MON_XAT_LAST_WRITE_KEY, date, why, why_max) != 0 ||
        set_no_page_yet(host_path, 0, why, why_max) != 0)
        return -1;
    return mon_xat_set_time(host_path, MON_XAT_HOST_WRITTEN_KEY, mtime, why, why_max);
}

/* An open of the file: the date of the read and/or the write, and the count one up, for the keys
 * the side file has. Measured with CONNECT-FILE (the same section, runs r2 and r3): R, RX and RC set
 * OPENED FOR READ, W and WA OPENED FOR WRITE, RW, WX and WC both; each counted 1; the close changed
 * none; a refused open changed none. file_dates_sync has run before. The count is a 16-bit word; an open past 65535 was not
 * measured: -1, and nothing is changed. */
/* file_dates_opened with the side-file lock held over all its reads and writes (mon_xat_lock): two processes that
 * open the same file are both counted (nd-lang BUGS B39). */
static int file_dates_opened_locked(const char* host_path, bool read, bool write, char* why, size_t why_max);
static int file_dates_opened(const char* host_path, bool read, bool write, char* why, size_t why_max) {
    if (mon_xat_lock(host_path, why, why_max) != 0) return -1;
    const int rc = file_dates_opened_locked(host_path, read, write, why, why_max);
    mon_xat_unlock();
    return rc;
}

static int file_dates_opened_locked(const char* host_path, bool read, bool write, char* why,
                             size_t why_max) {
    uint32_t v = 0;
    const uint32_t now = unix_to_nd_date(mon_clock_now());
    uint32_t count = 0;
    const int counted = mon_xat_get_u32(host_path, MON_XAT_OPEN_COUNT_KEY, &count, why, why_max);
    int r;
    if (counted < 0) return -1;
    if (counted && count >= 65535u) {
        snprintf(why, why_max, "%s has been opened %u times; the count after that was not measured "
                 "on SINTRAN III", host_path, (unsigned)count);
        return -1;
    }
    if (read) {
        r = mon_xat_get_u32(host_path, MON_XAT_LAST_READ_KEY, &v, why, why_max);
        if (r < 0 || (r > 0 && mon_xat_set_u32(host_path, MON_XAT_LAST_READ_KEY, now, why, why_max) != 0))
            return -1;
    }
    if (write) {
        r = mon_xat_get_u32(host_path, MON_XAT_LAST_WRITE_KEY, &v, why, why_max);
        if (r < 0 || (r > 0 && mon_xat_set_u32(host_path, MON_XAT_LAST_WRITE_KEY, now, why, why_max) != 0))
            return -1;
        /* a write may give the file pages: from here its pages are not known (M48) */
        if (set_no_page_yet(host_path, 0, why, why_max) != 0)
            return -1;
    }
    {
        /* The first open, also for read, makes a file with no type indexed: CREATE-FILE NAME,0 showed no type, and
         * after one open (INDEXED FILE) (lane 2, nd-lang docs/measurements/sintran-commands-2026-12-02.md section 5;
         * ue-installer-commands-lane2-2026-12-21.md section 5.12 case 2, where SET-TEMPORARY-FILE then gave FILE
         * TYPE ALREADY DEFINED). */
        uint32_t flags = 0;
        r = mon_xat_get_u32(host_path, MON_XAT_FILE_TYPE_FLAGS_KEY, &flags, why, why_max);
        if (r < 0)
            return -1;
        if ((r == 0 || flags == 0u) &&
            mon_xat_set_number(host_path, MON_XAT_FILE_TYPE_FLAGS_KEY, (long)FILETYPE_INDEXED, why,
                               why_max) != 0)
            return -1;
    }
    if (!counted) return 0;
    return mon_xat_set_u32(host_path, MON_XAT_OPEN_COUNT_KEY, count + 1u, why, why_max);
}

/* A program load (mon_file_table.h): SINTRAN III counts it as an open for read. Measured on lane 2
 * as SYSTEM with nd-lang probe MONWI/MONWK and command files PLE1-PLE3 (nd-lang
 * docs/measurements/program-load-object-entry-2026-12-09.md): a :PROG started by its name, by
 * NAME:PROG, by RECOVER and by PLACE-PROGRAM, and a :BPUN started as NAME:BPUN, each added 1 to the
 * open count and set the last-read date to the clock's time; the created and last-written dates,
 * the header and every other word of the 215B entry stayed as they were. The count was already 1
 * up while the program ran. */
int mon_file_program_loaded(const char* host_path, char* why, size_t why_max) {
    if (!host_path || !*host_path) {
        snprintf(why, why_max, "a program load with no file");
        return -1;
    }
    if (file_dates_sync(host_path, why, why_max) != 0) return -1;
    return file_dates_opened(host_path, true, false, why, why_max);
}

/* The domain and segment files placed on the ND-500 since this process started (word 0 bit 0 of
 * their entry, mon_file_held_by_nd500). On lane 2 the bit stayed set on PHELLO:DOM and HELLO:DOM
 * after AUTOMAKE-500-C00 and LED-B03 ran in the same log-in; when SINTRAN III clears it (a log-out,
 * a new boot, another user's domain) was not measured, so it is kept for the life of the process.
 * It is kept apart from the open-file table, which every program end resets. */
#define HELD_MAX 256
static char g_held[HELD_MAX][512];
static size_t g_held_count;
/* The files of a domain load that could not be counted, each with the reason. Only these files' open
 * counts are unknown: a failed load says nothing about another domain's files (BUGS.md M258; before,
 * one reason was kept for the life of the process and made every later :DOM, :PSEG, :DSEG and :DESC
 * count unknown). */
typedef struct {
    char path[512];
    char why[700];
} UncountedFile;
static UncountedFile g_uncounted[HELD_MAX];
static size_t g_uncounted_count;
static int g_uncounted_full;
/* Why the domain load being counted failed ("" while it has not). */
static char g_domain_count_why[700];

int mon_file_held_by_nd500(const char* host_path) {
    for (size_t i = 0; host_path && i < g_held_count; i++)
        if (strcmp(g_held[i], host_path) == 0) return 1;
    return 0;
}

/* Count one file of a domain load: 0, or -1 with g_domain_count_why set. */
static int domain_file_loaded(const char* user, const char* name, const char* type, int held) {
    char spec[160], path[512], why[300];
    snprintf(spec, sizeof spec, "(%s)%s", user, name);
    if (mon_translate_path(spec, type, path, sizeof path) != 0) {
        snprintf(g_domain_count_why, sizeof g_domain_count_why, "no host path for %s:%s", spec, type);
        return -1;
    }
    if (!mon_hf_exists(path)) {
        snprintf(g_domain_count_why, sizeof g_domain_count_why, "the placed domain's file %s:%s is not there",
                 spec, type);
        return -1;
    }
    if (mon_file_program_loaded(path, why, sizeof why) != 0) {
        snprintf(g_domain_count_why, sizeof g_domain_count_why, "%s:%s: %s", spec, type, why);
        return -1;
    }
    if (held && !mon_file_held_by_nd500(path)) {
        if (g_held_count >= HELD_MAX) {
            snprintf(g_domain_count_why, sizeof g_domain_count_why, "more than %d domain files placed",
                     HELD_MAX);
            return -1;
        }
        snprintf(g_held[g_held_count++], sizeof g_held[0], "%s", path);
    }
    return 0;
}

/* Mark one file of a load that could not be counted as unknown, with g_domain_count_why. A file
 * already marked keeps its first reason. A file with no host path is not marked: no walk can reach it. */
static void domain_file_uncounted(const char* user, const char* name, const char* type) {
    char spec[160], path[512];
    snprintf(spec, sizeof spec, "(%s)%s", user, name);
    if (mon_translate_path(spec, type, path, sizeof path) != 0) return;
    for (size_t i = 0; i < g_uncounted_count; i++)
        if (strcmp(g_uncounted[i].path, path) == 0) return;
    if (g_uncounted_count >= HELD_MAX) {
        /* No room to keep the mark: from now on no file's count is given as known, so a walk that
         * needs one stops by this name rather than give a count that is not known. */
        g_uncounted_full = 1;
        return;
    }
    snprintf(g_uncounted[g_uncounted_count].path, sizeof g_uncounted[0].path, "%s", path);
    snprintf(g_uncounted[g_uncounted_count].why, sizeof g_uncounted[0].why, "%s", g_domain_count_why);
    g_uncounted_count++;
}

/* The reason a file's open count is not known (a load of it could not be counted), or NULL. */
static const char* domain_file_uncounted_why(const char* host_path) {
    if (g_uncounted_full) return "more than 256 files of domain loads that could not be counted";
    for (size_t i = 0; host_path && i < g_uncounted_count; i++)
        if (strcmp(g_uncounted[i].path, host_path) == 0) return g_uncounted[i].why;
    return NULL;
}

void mon_file_domain_loaded(const struct MonDomainInfo* info) {
    if (!info || !info->known) return;
    g_domain_count_why[0] = '\0';
    if (!info->old_format) {
        if (domain_file_loaded(info->owner, info->name, "DOM", 1) != 0)
            domain_file_uncounted(info->owner, info->name, "DOM");
        return;
    }
    /* ND LED-B03 on lane 2: DESCRIPTION-FILE:DESC of the domain's directory, LED-B03:PSEG and
     * :DSEG, each 1 up. When one cannot be counted, the counts of all three are not known: which of
     * them SINTRAN III opened before it would have failed was not measured. */
    if (domain_file_loaded(info->owner, "DESCRIPTION-FILE", "DESC", 0) != 0 ||
        domain_file_loaded(info->segment_owner, info->segment_name, "PSEG", 1) != 0 ||
        domain_file_loaded(info->segment_owner, info->segment_name, "DSEG", 1) != 0) {
        domain_file_uncounted(info->owner, "DESCRIPTION-FILE", "DESC");
        domain_file_uncounted(info->segment_owner, info->segment_name, "PSEG");
        domain_file_uncounted(info->segment_owner, info->segment_name, "DSEG");
    }
}

/* Cleanup handler for atexit */
static void mon_file_table_cleanup(void) {
    /* The shell ends: the console session logs out (the terminal's scratch file) */
    mon_session_logout();

    /* Close all scratch files first (deletes them) */
    mon_close_all_scratch_files();

    /* Close remaining open files */
    mon_file_table_reset();
}

void mon_file_table_register_cleanup(void) {
    if (!g_cleanup_registered) {
        atexit(mon_file_table_cleanup);
        g_cleanup_registered = 1;
    }
}

int mon_populate_object_entry_from_host(ObjectEntry* entry,
                                         const char* host_path,
                                         const char* sintran_name,
                                         const char* sintran_type) {
    if (!entry) return -1;

    /* Clear entry */
    memset(entry, 0, sizeof(ObjectEntry));

    /* Set header - mark as used */
    entry->header = HEADER_USED;

    /* Set filename. The 16-byte field holds up to 16 chars; the 0x27
     * terminator is present only when the name is SHORTER than the field
     * (SINTRAN object-entry layout). Capping at 15 truncated full-length
     * names like DESCRIPTION-FILE to DESCRIPTION-FIL, which broke
     * CONVERT-DOMAIN's old-format (:PSEG/:DSEG/:LINK/:DESC) lookups. */
    if (sintran_name) {
        size_t name_len = strlen(sintran_name);
        if (name_len > 16) name_len = 16;
        memcpy(entry->object_name, sintran_name, name_len);
        if (name_len < 16) entry->object_name[name_len] = SINTRAN_STRING_END;
    }

    /* Set type/extension: 4-byte field, up to 4 chars, terminator only when
     * shorter. Capping at 3 truncated DESC/PSEG/DSEG/LINK to 3 chars. */
    if (sintran_type) {
        size_t type_len = strlen(sintran_type);
        if (type_len > 4) type_len = 4;
        memcpy(entry->type, sintran_type, type_len);
        if (type_len < 4) entry->type[type_len] = SINTRAN_STRING_END;
    }

    /* Set access bits - full read/write for owner and public */
    entry->access_bits = 0x1F1F;

    /* Get host file stats */
    if (host_path) {
        MonHostStat st;
        if (mon_hf_stat(host_path, &st) == 0 && st.exists) {
            /* File size */
            entry->bytes_in_file = (uint32_t)st.size;
            entry->pages_in_file = (st.size + SINTRAN_PAGE_SIZE - 1) / SINTRAN_PAGE_SIZE;

            /* Timestamps */
            entry->date_created = unix_to_nd_date((time_t)st.ctime);
            entry->date_read = unix_to_nd_date((time_t)st.atime);
            entry->date_written = unix_to_nd_date((time_t)st.mtime);
        }
    }

    /* Set open counts */
    entry->current_open_count = 1;
    entry->total_open_count = 1;

    return 0;
}

int mon_open_scratch_file(const char* filename, const char* filetype) {
    /* Scratch files are detected automatically if user is "SCRATCH".
     * This function just calls mon_file_open with random read/write mode. */
    return mon_file_open(filename, filetype, ACCESS_RAND_RDWR);
}

int mon_ensure_scratch_file(void) {
    /* The scratch file is open as file 100B when a program starts: SINTRAN III gave a PLANC-500
     * program 124B for 1B on 100B (open for random access) and an ND-100 program its size for
     * 62B on 100B (nd-lang tests/moncall M1 and M62). A program's end (MON 0B) closes every file,
     * the scratch file too, so a front end calls this before each program. Opens it only when
     * the configuration asks for it (mon_config_get_auto_scratch_64) and it is not open. */
    if (!mon_config_get_auto_scratch_64()) return -1;
    /* Closed by a program of this log-in with 43B: not opened again until the next log-in (lane 2, probe
     * MSCL then MONSC and RT-LOADER in one log-in; BUGS.md M44). */
    if (mon_session()->scratch_closed_by_program) return -1;
    OpenFileEntry* scr = mon_file_table_get(64 /* file 100B */);
    if (scr && scr->in_use) return 64;
    return mon_open_terminal_scratch_file();
}

int mon_open_terminal_scratch_file(void) {
    /* SINTRAN III keeps one scratch file per terminal, (SCRATCH)SCRATCHnn:DATA, on the disc: the
     * lane-2 pack (ND5000.IMG) holds SCRATCH01 34 pages, SCRATCH02 8, SCRATCH03 and 04 5 each,
     * 05 and up 0. On lane 2 (SINTRAN III VSX/500 L on nd100x, terminal 1) @LIST-OPEN-FILES gave
     * FILE NUMBER 000100 : (PACK-ONE:SCRATCH)SCRATCH01:DATA;1 for user LANE2 and for SYSTEM, and
     * probe MONSC saw on 100B the size of SCRATCH01 (62B: 69632 bytes, 34 pages) and its block 0
     * word 0 (046105B) at its first run, and the word it wrote itself (046106B) at the next run
     * in the same log-in (nd-lang docs/measurements/nd100-compilers-shell-2026-11-30.md section
     * 21). So the file is opened as it is and never deleted; what a log-out does to it is in
     * mon_session_logout. */
    MonSession* s = mon_session();
    if (s->scratch_file[0] == '\0') {
        mon_session_set_terminal(s, s->terminal_no);
        if (s->scratch_file[0] == '\0') return -1;   /* no background program left for this terminal */
    }
    int file_number = mon_file_open(s->scratch_file, "DATA", ACCESS_RAND_RDWR);
    if (file_number < 0) return file_number;
    OpenFileEntry* e = mon_file_table_get(file_number);
    if (e && e->in_use) {
        e->is_terminal_scratch = true;
    }
    return file_number;
}

void mon_file_table_close_terminal_scratch(MonSession* session) {
    /* The terminal's scratch file belongs to the terminal (its background program BAKnn), not to the
     * record that served it: a session taken off the list has no terminal, so it holds no scratch
     * file (mon_session_remove). Closed, kept as it is: this is not a log-out (end_terminal_scratch). */
    if (!session) return;
    for (int i = 0; i < FILE_TABLE_SIZE; i++) {
        OpenFileEntry* e = &session->open_files[i];
        if (e->in_use && e->is_terminal_scratch) {
            mon_log(MON_LOG_INFO, "Terminal scratch file %d closed, kept: %s (the session has no terminal)",
                    FILE_NUMBER_MIN + i, e->host_path);
            close_host_file(e);
            memset(e, 0, sizeof *e);
        }
    }
}

static void release_session(void);

void mon_session_logout(void) {
    release_session();
    mon_session()->old_user[0] = '\0';
    /* A new log-in opens the terminal's scratch file again, also after a program of this one closed it
     * (lane 2: FILE-STATISTICS of SCRATCH01 OPENED one time more at each log-in; probe MSCL). */
    mon_session()->scratch_closed_by_program = false;
    /* DISABLE-ESCAPE-FUNCTION does not last past a log-out: on lane 2 ESCAPE was off for the programs
     * after it, and on again after LOGOUT and a new log-in, also when SYSTEM on another terminal had
     * turned it off (nd-lang docs/measurements/escape-function-2026-12-10.md section 3). It is the
     * log-out: CPRLOGOUT clears DFLAG bit 5IESC (NDInsight SINTRAN/NPL-SOURCE/NPL/RP-P2-1.NPL 072177B);
     * the bit is in the terminal's datafield record (mon_device_records.h). */
    mon_set_escape_enabled(1u, true);
    /* The five user parameters (56B, 57B) do not last past a log-out: on lane 2 as LANE2, 56B set
     * 1 2 3 4 5, 57B gave them back in the next program, and after LOGOUT and a new log-in 57B gave
     * five zeros (nd-lang probes MONUP, MONUQ; docs/measurements/moncall-56b-57b-logout-2026-12-11.md). Whether the log-out or the log-in clears them is not told apart. */
    memset(mon_session()->user_param, 0, sizeof mon_session()->user_param);
}

/* The terminal's scratch file of the session served, when the session ends. */
static void end_terminal_scratch(void) {
    /* What a log-out does to the terminal's scratch file, measured on lane 2 (SINTRAN III VSX/500 L
     * on nd100x, terminal 1, probe MONSC; nd-lang docs/measurements/nd100-compilers-shell-
     * 2026-11-30.md section 21):
     *  - a log-in whose programs wrote SCRATCH01 (as LANE2, then as SYSTEM): after LOGOUT and a
     *    new log-in, 117B on block 0 gave 0, not the word written; the pack taken off after the
     *    run held SCRATCH01 with every byte 0;
     *  - a log-in whose programs did not write it (SYSTEM at the boot: ND and START-SWAPPER
     *    only): the next log-in read the pack's old word 046105B, so nothing was cleared.
     * So the content goes at the log-out of a log-in that wrote the file; that "wrote" is the
     * condition is inference from those two cases. The length stays: 62B gave a length at the
     * new log-in, 71680 bytes after 69632 before; the page more is not modelled (BUGS.md M44).
     * Whether SINTRAN III writes zeros or hands out new empty pages is not known; reads see 0. */
    MonSession* s = mon_session();
    char path[512] = "";
    for (int i = 0; i < FILE_TABLE_SIZE; i++) {
        OpenFileEntry* e = &s->open_files[i];
        if (e->in_use && e->is_terminal_scratch) {
            snprintf(path, sizeof path, "%s", e->host_path);
            close_host_file(e);
            memset(e, 0, sizeof *e);
        }
    }
    if (!s->scratch_written) return;
    s->scratch_written = false;
    if (path[0] == '\0' && mon_translate_path(s->scratch_file, "DATA", path, sizeof path) != 0) return;
    MonHostFile* f = hf_open(path, "r+b");
    if (!f) return;
    uint64_t size = 0;
    long len = mon_hf_size(f, &size) == 0 && size <= (uint64_t)LONG_MAX ? (long)size : -1;
    if (len > 0) {
        static const uint8_t zero[2048];
        long done = 0;
        while (done < len) {
            size_t k = (size_t)((len - done) < (long)sizeof zero ? (len - done) : (long)sizeof zero);
            if (mon_hf_pwrite(f, (uint64_t)done, zero, k) != (long)k) break;
            done += (long)k;
        }
    }
    mon_hf_close(f);
    mon_log(MON_LOG_INFO, "Log-out: the terminal's scratch file %s set to 0, %ld bytes kept", path, len);
}

bool mon_is_scratch_file(int file_number) {
    file_number = mon_file_number_resolve(file_number);
    if (!mon_file_table_is_valid_file_number(file_number)) {
        return false;
    }
    int index = file_number - FILE_NUMBER_MIN;
    return mon_session()->open_files[index].in_use && mon_session()->open_files[index].is_scratch;
}

void mon_close_all_scratch_files(void) {
    for (int i = 0; i < FILE_TABLE_SIZE; i++) {
        if (mon_session()->open_files[i].in_use && mon_session()->open_files[i].is_scratch) {
            int file_number = FILE_NUMBER_MIN + i;
            char path_copy[256];
            strncpy(path_copy, mon_session()->open_files[i].host_path, sizeof(path_copy) - 1);
            path_copy[sizeof(path_copy) - 1] = '\0';

            /* Close the file handle */
            if (mon_session()->open_files[i].host_file) {
                mon_hf_close(mon_session()->open_files[i].host_file);
                mon_session()->open_files[i].host_file = NULL;
            }
            share_release(&mon_session()->open_files[i]);

            /* Delete the file (unless persistence is requested - see mon_close_file). The
             * terminal's scratch file is never deleted (mon_open_terminal_scratch_file). */
            const bool lasting = mon_session()->open_files[i].is_terminal_scratch;
            /* Clear entry */
            memset(&mon_session()->open_files[i], 0, sizeof(OpenFileEntry));
            if (lasting) {
                mon_log(MON_LOG_INFO, "Scratch file %d closed, kept: %s (the terminal's)", file_number, path_copy);
            } else if (path_copy[0] != '\0') {
                if (getenv("ND500X_KEEP_SCRATCH")) {
                    mon_log(MON_LOG_INFO, "Scratch file %d kept: %s (ND500X_KEEP_SCRATCH)", file_number, path_copy);
                } else {
                    mon_hf_remove(path_copy);
                    mon_log(MON_LOG_INFO, "Scratch file %d deleted: %s", file_number, path_copy);
                }
            }
        }
    }
}

/* What the session served holds, given back. The log-out typed by the user uses it too; after that the
 * session goes on. */
static void release_session(void) {
    release_session_reservations();
    end_terminal_scratch();
    mon_close_all_scratch_files();
    mon_session()->file_generation = 0;   /* also the files of programs that started this one */
    mon_file_table_close_all_for_exit(NULL);
}

void mon_session_end(MonSession* session) {
    MonSession* before = mon_session_serve(session);
    MonSession* s = mon_session();
    s->ended = true;
    s->program.loaded = false;
    s->caller_count = 0u;
    release_session();
    mon_command_pending_drop(s);
    mon_mode_session_gone(s);   /* its MODE jobs, before its files close */
    mon_rt_loader_session_gone(s);   /* its RT LOADER dialogue */
    mon_file_session_gone(s);
    (void)mon_session_serve(before);
}

bool mon_file_number_refused_below_100(MonContext* ctx, uint32_t file_no) {
    if (file_no >= 0100u || is_mass_storage_file(file_no)) return false;
    mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER); /* 174B Illegal parameter */
    return true;
}

OpenFileEntry* mon_file_for_transfer(MonContext* ctx, uint32_t file_no) {
    if (file_no > 0177777u) {
        mon_set_error(ctx, MON_ERR_FILE_NUMBER_RANGE);  /* 127B File number out of range */
        return NULL;
    }
    if (file_no == 1u) {
        mon_set_error(ctx, MON_ERR_NOT_MASS_STORAGE);   /* 133B Not mass storage file */
        return NULL;
    }
    OpenFileEntry* entry = is_mass_storage_file(file_no) ? mon_file_table_get((int)file_no) : NULL;
    if (!entry || !entry->in_use) {
        mon_set_error(ctx, MON_ERR_FILE_NOT_OPEN);      /* 132B No file opened with this number */
        return NULL;
    }
    return entry;
}

/* A flagged file written with a byte of odd parity: it can no longer be kept plain, so the
 * flag is taken off (mon_parity_unflag_path: the parity goes back into every byte on the
 * host, the key out of the side file) and the file is raw from now on, for every open of it.
 * A mixed file is never flagged. Returns 0, or -1 when the file could not be converted. */
static int parity_unflag_open_file(OpenFileEntry* entry) {
    char why[1200];
    mon_hf_flush(entry->host_file);
    if (mon_parity_unflag_path(entry->host_path, why, sizeof why) != 0) {
        mon_log(MON_LOG_WARN, "MON WRITE: '%s' could not be unflagged: %s", entry->host_path, why);
        return -1;
    }
    mon_log(MON_LOG_INFO, "MON WRITE: '%s' got a byte with odd parity: parity put back into the"
            " file, " MON_XAT_PARITY_KEY " cleared", entry->host_path);
    for (int i = 0; i < FILE_TABLE_SIZE; i++) {
        OpenFileEntry* o = &mon_session()->open_files[i];
        if (!o->in_use || !o->host_file || strcmp(o->host_path, entry->host_path) != 0) continue;
        o->parity_flag = false;
        /* every read goes to its byte position through the host, so no read is left stale */
        if (o != entry) mon_hf_flush(o->host_file);
    }
    return 0;
}

int mon_file_table_make_raw(OpenFileEntry* entry) {
    if (!entry || !entry->in_use || !entry->parity_flag) return 0;
    return parity_unflag_open_file(entry);
}

/* The one place a program's bytes leave an open file: read at the entry's place (host_pos), with
 * even parity put into bit 7 of every byte of a flagged file (one byte in, one byte out, so
 * positions stay the same). *failed: the host could not read (an end of file is no failure). */
static size_t file_get(OpenFileEntry* entry, uint8_t* buf, size_t n, bool* failed) {
    const long r = n ? mon_hf_pread(entry->host_file, entry->host_pos, buf, n) : 0;
    *failed = r < 0;
    const size_t got = r > 0 ? (size_t)r : 0u;
    entry->host_pos += got;
    if (entry->parity_flag) mon_parity_add_buf(buf, got);
    return got;
}

/* Write at the entry's place, or at the end for an append open ("ab"), and move the place past
 * the bytes written. */
static size_t host_put(OpenFileEntry* entry, const uint8_t* buf, size_t n) {
    if (entry->host_append) {
        uint64_t end = 0;
        if (mon_hf_size(entry->host_file, &end) != 0) return 0;
        entry->host_pos = end;
    }
    const long w = mon_hf_pwrite(entry->host_file, entry->host_pos, buf, n);
    if (w <= 0) return 0;
    entry->host_pos += (uint64_t)w;
    return (size_t)w;
}

/* The one place a program's bytes reach an open file: written at the entry's place. For a
 * flagged file every byte must have even parity and is written with bit 7 clear; a byte of odd
 * parity takes the flag off first (parity_unflag_open_file) and the bytes go as they are. */
static size_t file_put(OpenFileEntry* entry, const uint8_t* buf, size_t n) {
    if (entry->is_terminal_scratch && n) {
        mon_session()->scratch_written = true;   /* mon_session_logout clears it then */
    }
    if (entry->parity_flag && n) {
        MonParityCount c;
        mon_parity_check_buf(buf, n, &c);
        if (c.odd) {
            if (parity_unflag_open_file(entry) != 0) return 0;
        } else {
            uint8_t plain[512];
            size_t done = 0;
            while (done < n) {
                size_t k = (n - done) < sizeof plain ? (n - done) : sizeof plain;
                memcpy(plain, buf + done, k);
                mon_parity_strip_buf(plain, k);
                size_t w = host_put(entry, plain, k);
                done += w;
                if (w != k) break;
            }
            return done;
        }
    }
    return n ? host_put(entry, buf, n) : 0u;
}

size_t mon_file_host_read(OpenFileEntry* entry, uint8_t* buf, size_t n) {
    if (!entry || !entry->host_file) return 0;
    bool failed;
    const size_t got = file_get(entry, buf, n, &failed);
    if (got) mon_session()->program.input_taken++;
    return got;
}

static void pages_noted(OpenFileEntry* entry, uint64_t size, uint64_t offset, uint64_t n);

size_t mon_file_host_write(OpenFileEntry* entry, const uint8_t* buf, size_t n) {
    if (!entry || !entry->host_file) return 0;
    uint64_t hsize = 0;
    if (mon_hf_size(entry->host_file, &hsize) != 0) return 0;
    pages_noted(entry, hsize, entry->host_pos, n);
    return file_put(entry, buf, n);
}

int mon_file_host_seek(OpenFileEntry* entry, uint64_t pos) {
    if (!entry || !entry->host_file) return -1;
    entry->host_pos = pos;
    return 0;
}

uint64_t mon_file_host_tell(const OpenFileEntry* entry) {
    return entry ? entry->host_pos : 0u;
}

int mon_file_host_flush(OpenFileEntry* entry) {
    if (!entry || !entry->host_file) return -1;
    return mon_hf_flush(entry->host_file);
}

bool mon_file_host_at_end(OpenFileEntry* entry) {
    uint64_t size = 0;
    if (!entry || !entry->host_file || mon_hf_size(entry->host_file, &size) != 0) return false;
    return entry->host_pos >= size;
}

/* SINTRAN III keeps a file in whole pages of 2048 bytes: a block read reaches to the end of the
 * page that holds the file's last byte, and the first block past that page is 022B No such page.
 * nd-lang probe FLB on lane 2 (docs/measurements/file-last-page-lane2-2026-12-14.md): MON 7B on a
 * file of 8483 bytes, block size 512, gave blocks 16-19 (bytes 8192-10239) and 022B for block 20;
 * MAC-1628C reads its source this way. On the disc the bytes after the byte count are what the
 * page holds (lane 2 printed leftover bytes there); the host file holds only the file's bytes, so
 * they are given as 0, as 117B does (MONPO). An empty file has no page: every block is 022B. */
int mon_file_read_block(OpenFileEntry* entry, uint32_t block, uint8_t* buf, uint32_t n) {
    if (!entry->host_file) return MON_ERR_FILE_NOT_OPEN;
    const long long offset = (long long)block * n;
    uint64_t hsize = 0;
    if (mon_hf_size(entry->host_file, &hsize) != 0) return MON_ERR_TRANSFER_ERROR;
    const long long size = (long long)hsize;
    const long long pages_end = (size + 2047) / 2048 * 2048;
    if (offset >= pages_end) return MON_ERR_NO_SUCH_PAGE;   /* 022B No such page (MONPF 07, FLB 16) */
    size_t got = 0;
    bool failed = false;
    if (offset < size) {
        entry->host_pos = (uint64_t)offset;
        got = file_get(entry, buf, n, &failed);
    }
    if (got < n) {
        if (failed) return MON_ERR_TRANSFER_ERROR;
        memset(buf + got, 0, n - got);
    }
    entry->current_position = (uint32_t)(offset + n);
    return 0;
}

int mon_file_read_at(OpenFileEntry* entry, int32_t block, uint32_t block_size, uint8_t* buf,
                     uint32_t n, uint32_t* got) {
    *got = 0;
    if (!entry->host_file) return MON_ERR_FILE_NOT_OPEN;
    const long long offset = (block == -1) ? (long long)entry->current_position
                                           : (long long)block * block_size;
    uint64_t hsize = 0;
    if (mon_hf_size(entry->host_file, &hsize) != 0) return MON_ERR_TRANSFER_ERROR;
    const long long size = (long long)hsize;
    if (offset >= size) {
        /* nothing there: a positioned read 022B No such page, a read of "the next" 003B End of
         * file (the 117B rules, carve 006-S3FS RFILE 102130B, see 117B's YAML) */
        return (block == -1) ? MON_ERR_END_OF_FILE : MON_ERR_NO_SUCH_PAGE;
    }
    entry->host_pos = (uint64_t)offset;
    bool failed;
    const size_t r = file_get(entry, buf, n, &failed);
    if (r == 0 && failed) return MON_ERR_TRANSFER_ERROR;
    *got = (uint32_t)r;
    entry->current_position = (uint32_t)(offset + (long long)r);
    return 0;
}

int mon_nd500_transfer_area(uint32_t address, uint32_t count) {
    if ((address & 1u) != 0u) return MON_ERR_ODD_BYTE_ADDRESS;   /* 1004B, G120 cases 2, 4, 8, 10, 13 */
    if ((count & 1u) != 0u) return MON_ERR_ODD_BYTECOUNT;        /* 1005B, G120 cases 3, 9, 11 */
    return 0;
}

int mon_file_size(OpenFileEntry* entry, uint32_t* size) {
    *size = 0;
    if (!entry->host_file) return MON_ERR_FILE_NOT_OPEN;
    uint64_t end = 0;
    if (mon_hf_size(entry->host_file, &end) != 0) return MON_ERR_TRANSFER_ERROR;
    *size = (uint32_t)end;
    return 0;
}

int mon_file_bytes_in_file(OpenFileEntry* entry, uint32_t* count) {
    *count = 0;
    /* A sequential-write open (access 0) starts the count at 0 and every write raises it (seq_write_length): 62B
     * gave 0 right after such an open of a file that held ten bytes (nd-lang probe MOWZ on lane 2, 2026-12-23,
     * BUGS M16), not the host file's length, which the close only cuts later. */
    if (entry->max_bytes_set || entry->seq_write_length) {
        *count = entry->object_entry.bytes_in_file;
        return 0;
    }
    return mon_file_size(entry, count);
}

void mon_file_set_bytes_in_file(OpenFileEntry* entry, uint32_t count) {
    entry->object_entry.bytes_in_file = count;
    entry->max_bytes_set = true;   /* the close applies this length to the host file */
}

/* The runs of whole pages left out of an open file (OpenFileEntry hole_count): a write that starts on a page past
 * the last one the file holds leaves the pages between out; a later write that reaches one of them gives it back.
 * More runs than the entry keeps: page_skipped, the pages not known. */
static void hole_keep(OpenFileEntry* entry, uint32_t first, uint32_t last) {
    if (entry->hole_count >= sizeof entry->hole_first / sizeof entry->hole_first[0]) {
        entry->page_skipped = true;
        return;
    }
    entry->hole_first[entry->hole_count] = first;
    entry->hole_last[entry->hole_count] = last;
    entry->hole_count++;
}

static void holes_written(OpenFileEntry* entry, uint32_t a, uint32_t b) {
    uint8_t i = 0;
    while (i < entry->hole_count) {
        const uint32_t f = entry->hole_first[i], l = entry->hole_last[i];
        if (b < f || a > l) {
            i++;
            continue;
        }
        /* the run loses [a, b]: what is left before it stays here, what is left after it is kept as a new run */
        const bool before = a > f, after = b < l;
        if (before) {
            entry->hole_last[i] = a - 1u;
            i++;
        } else {
            entry->hole_count--;
            entry->hole_first[i] = entry->hole_first[entry->hole_count];
            entry->hole_last[i] = entry->hole_last[entry->hole_count];
        }
        if (after) hole_keep(entry, b + 1u, l);
    }
}

/* A write of n bytes at offset into a file that held size bytes before it: the pages it leaves out and gives back */
static void pages_noted(OpenFileEntry* entry, uint64_t size, uint64_t offset, uint64_t n) {
    const uint64_t held = (size + SINTRAN_PAGE_SIZE - 1u) / SINTRAN_PAGE_SIZE;
    const uint64_t a = offset / SINTRAN_PAGE_SIZE;
    if (a > UINT32_MAX || (n != 0u && (offset + n - 1u) / SINTRAN_PAGE_SIZE > UINT32_MAX)) {
        entry->page_skipped = true;
        return;
    }
    if (a > held) hole_keep(entry, (uint32_t)held, (uint32_t)(a - 1u));
    if (n != 0u) holes_written(entry, (uint32_t)a, (uint32_t)((offset + n - 1u) / SINTRAN_PAGE_SIZE));
}

int mon_file_write_at(OpenFileEntry* entry, int32_t block, uint32_t block_size, const uint8_t* buf,
                      uint32_t n) {
    if (!entry->host_file) return MON_ERR_FILE_NOT_OPEN;
    const long long offset = (block == -1) ? (long long)entry->current_position
                                           : (long long)block * block_size;
    uint64_t hsize = 0;
    if (mon_hf_size(entry->host_file, &hsize) != 0) return MON_ERR_TRANSFER_ERROR;
    long long size = (long long)hsize;
    entry->host_pos = hsize;
    /* a write that starts after the end: the bytes between are 0 (the file grows to the start
     * of the write even when nothing is written, nd-lang probe MONPR case 03) */
    static const uint8_t zeros[512];
    /* A page between the end and the start of the write: SINTRAN III gives an indexed file only the pages written
     * (a file with holes has fewer pages than its bytes fill), so the count kept at the close would be wrong unless
     * a later write gives the page back (pages_noted). The bytes 0 below are not counted as a write of the page. */
    pages_noted(entry, (uint64_t)size, (uint64_t)offset, n);
    while (size < offset) {
        const size_t k = (size_t)((offset - size) < (long long)sizeof zeros ? (offset - size) : (long long)sizeof zeros);
        if (file_put(entry, zeros, k) != k) return MON_ERR_TRANSFER_ERROR;
        size += (long long)k;
    }
    entry->host_pos = (uint64_t)offset;
    if (n && file_put(entry, buf, n) != n) return MON_ERR_TRANSFER_ERROR;
    mon_hf_flush(entry->host_file);
    entry->current_position = (uint32_t)(offset + n);
    mon_file_note_write(entry);
    return 0;
}

int mon_file_write_block(OpenFileEntry* entry, uint32_t block, const uint8_t* buf, uint32_t n) {
    if (!entry->host_file) return MON_ERR_FILE_NOT_OPEN;
    const long long offset = (long long)block * n;
    uint64_t hsize = 0;
    if (mon_hf_size(entry->host_file, &hsize) != 0) return MON_ERR_TRANSFER_ERROR;
    pages_noted(entry, hsize, (uint64_t)offset, n);
    entry->host_pos = (uint64_t)offset;
    if (file_put(entry, buf, n) != n) return MON_ERR_TRANSFER_ERROR;
    mon_hf_flush(entry->host_file);
    entry->current_position = (uint32_t)(offset + n);
    mon_file_note_write(entry);
    return 0;
}

/* ------------------------------------------------------------------
 * LIST-FILES, COPY-FILE and the program a name typed at the @ prompt names, as SINTRAN III
 * VSX/500 L did them at the prompt on lane 2 (nd-lang docs/measurements/
 * sintran-commands-2026-12-02.md, runs r2 and r3; logged in as LANE2).
 * ------------------------------------------------------------------ */

/* The current user in capitals, checked against USERS.JSON. 0, or MON_FILE_DELETE_STOP. */
static int current_user_upper(char* me_upper, char* why, size_t why_max) {
    const char* me = mon_config_get_current_user();
    size_t k;
    char text[160];
    if (!me || !me[0]) return delete_stop(why, why_max, "no logged-in user is set");
    for (k = 0; me[k] && k < SINTRAN_MAX_USER; k++) me_upper[k] = (char)toupper((unsigned char)me[k]);
    me_upper[k] = '\0';
    if (!mon_config_get_user_index(me_upper, NULL, NULL)) {
        snprintf(text, sizeof text, "the logged-in user %s is not in the user list of the "
                 "SINTRAN root", me_upper);
        return delete_stop(why, why_max, text);
    }
    return 0;
}

int mon_file_user_resolve(const char* given, char* user, size_t size, char* why, size_t why_max) {
    char uwhy[200];
    int r;
    if (!given || !given[0]) return MON_ERR_NO_SUCH_USER_MAIN;
    /* The one user lookup (mon_user_match_shortened: COMPS, an exact name wins, a start of one user is
     * that user; (UTIL) listed UTILITY's files, r3) */
    r = mon_user_match_shortened(given, strlen(given), user, size, uwhy, sizeof uwhy);
    if (r == 047) return MON_ERR_NO_SUCH_USER_MAIN; /* (NOUSER) and (NOUSER)X, r3 */
    if (r == 045) return delete_stop(why, why_max, "a shortened user name that fits more than "
                                     "one user (not measured here)");
    if (r != 0) return delete_stop(why, why_max, uwhy);
    return 0;
}

static int list_entry_order(const void* a, const void* b) {
    const MonFileListEntry* x = a;
    const MonFileListEntry* y = b;
    return (x->object_index > y->object_index) - (x->object_index < y->object_index);
}

int mon_file_list(const char* user, const char* name, const char* type, MonFileListEntry* out,
                  size_t max, size_t* count, char* why, size_t why_max) {
    char me_upper[SINTRAN_MAX_USER + 1];
    char probe[128], host[512], dir[512], path[1024], text[200];
    const char* sep;
    MonHostName* hn = NULL;
    size_t hn_n = 0, hi;
    size_t n = 0;
    int r = current_user_upper(me_upper, why, why_max);
    if (r) return r;
    *count = 0;
    snprintf(probe, sizeof probe, "(%s)X", user);
    if (mon_translate_path(probe, "X", host, sizeof host) != 0)
        return delete_stop(why, why_max, "the user folder does not fit a host path");
    sep = host_last_separator(host);
    if (!sep || (size_t)(sep - host) >= sizeof dir) return delete_stop(why, why_max, "the user folder does not fit a host path");
    memcpy(dir, host, (size_t)(sep - host));
    dir[sep - host] = '\0';
    if (mon_hf_names(dir, &hn, &hn_n) != 0) return 0; /* a user with no folder has no files */
    /* Files the host put there with no number get theirs in name order, not in the order the
     * host lists the folder (object_index_at_create gives a made file its number at once). */
    if (number_unnumbered_files(user, dir, NULL) != 0) {
        mon_hf_names_free(hn);
        snprintf(text, sizeof text, "no object index for a file of %s: " MON_CONFIG_USER_FILE
                 " could not be read or written", user);
        return delete_stop(why, why_max, text);
    }
    for (hi = 0; hi < hn_n; hi++) {
        const char* const dname = hn[hi];
        char hname[64], htype[32], name_type[100];
        const char* dot;
        unsigned di, ui, oi;
        size_t k, nlen;
        if (dname[0] == '.' || mon_xat_is_side_file(dname)) continue;
        dot = strrchr(dname, '.');
        if (!dot) continue; /* a host file with no type is no SINTRAN file */
        nlen = (size_t)(dot - dname);
        if (nlen == 0 || nlen >= sizeof hname || strlen(dot + 1) >= sizeof htype) continue;
        for (k = 0; k < nlen; k++) hname[k] = (char)toupper((unsigned char)dname[k]);
        hname[nlen] = '\0';
        for (k = 0; dot[1 + k]; k++) htype[k] = (char)toupper((unsigned char)dot[1 + k]);
        htype[k] = '\0';
        /* Each part of the pattern is the start of the same part of the name, an empty part
         * fits all: ABC listed ABCDEF:DATA and ABCXYZ:SYMB, :DA the DATA files, F
         * FMAC-1408D:BPUN and F1 to F4, HELLO:C both HELLO:C and HELLO:CAT (r3). */
        if (sintran_comps(name, hname) == SINTRAN_NO_MATCH) continue;
        if (sintran_comps(type, htype) == SINTRAN_NO_MATCH) continue;
        snprintf(path, sizeof path, "%s/%s", dir, dname);
        if (strcmp(user, me_upper) != 0) {
            unsigned tier;
            char rwhy[200];
            /* (RONNY) listed nothing as LANE2, while (RONNY)TEST:SYMB is there and COPY-FILE
             * of it gave NOT READ ACCESS; SYSTEM's and UTILITY's files, which LANE2 may read,
             * were listed (r3). That a file is left out because the user may not read it is an
             * inference from that one case. */
            if (mon_rights_for_user(path, me_upper, &tier, rwhy, sizeof rwhy) != 0) {
                mon_hf_names_free(hn);
                return delete_stop(why, why_max, rwhy);
            }
            if (!(tier & MON_RIGHT_R)) continue;
        }
        snprintf(name_type, sizeof name_type, "%s:%s", hname, htype);
        if (!mon_config_get_object_index(user, name_type, &di, &ui, &oi)) {
            mon_hf_names_free(hn);
            snprintf(text, sizeof text, "no object index for (%s)%s in " MON_CONFIG_USER_FILE,
                     user, name_type);
            return delete_stop(why, why_max, text);
        }
        if (n >= max) {
            mon_hf_names_free(hn);
            return delete_stop(why, why_max, "more files than the listing holds");
        }
        snprintf(out[n].name_type, sizeof out[n].name_type, "%s", name_type);
        out[n].object_index = oi;
        n++;
    }
    mon_hf_names_free(hn);
    /* In the order of the object index: FILE 0, 1, 2 ... as the files were put on the pack,
     * SYSTEM's HELLO files as FILE 28, 55, 56, 62, 82 (ndtool's octal slots 34, 67, 70, 76,
     * 122; r3). */
    qsort(out, n, sizeof out[0], list_entry_order);
    *count = n;
    return 0;
}

/* The bytes of one host file into another, which is made empty first. 0, or -1 with why. */
static int copy_host_bytes(const char* from, const char* to, char* why, size_t why_max) {
    MonHostFile* in = hf_open(from, "rb");
    MonHostFile* outf;
    char buf[8192];
    uint64_t at = 0;
    long k;
    int bad = 0;
    if (!in) return delete_stop(why, why_max, "the host could not open the source file");
    outf = hf_open(to, "wb");
    if (!outf) {
        mon_hf_close(in);
        return delete_stop(why, why_max, "the host could not open the destination file");
    }
    while ((k = mon_hf_pread(in, at, buf, sizeof buf)) > 0) {
        if (mon_hf_pwrite(outf, at, buf, (size_t)k) != k) { bad = 1; break; }
        at += (uint64_t)k;
    }
    if (k < 0) bad = 1;
    mon_hf_close(in);
    if (mon_hf_close(outf) != 0) bad = 1;
    if (bad) return delete_stop(why, why_max, "the host could not copy the file's bytes");
    return 0;
}

/* The destination of COPY-FILE. dest_new: "NAME" in quotes, a file made new. Fills path. */
static int copy_destination(const char* spec, int dest_new, const char* me_upper, char* path,
                            size_t path_max, char* why, size_t why_max) {
    SintranFileName fn;
    char me2[SINTRAN_MAX_USER + 1];
    char sintran[64];
    int r;
    if (!dest_new) {
        /* No quotes: the file must be there; no type is :SYMB (NEW1,ABCXYZ gave "NEW1" NO
         * SUCH FILE NAME with NEW1:DATA there; NEW,ONLY:DATA wrote NEW7:SYMB, the one :SYMB
         * of the NEW files; NEW1:DATA,ABCXYZ wrote over NEW1:DATA; r3). */
        r = find_existing(spec, 0, "SYMB", false, &fn, me2, path, path_max, why, why_max);
        if (r) return r;
        if (fn.dir[0])
            return delete_stop(why, why_max, "COPY-FILE to a file of another directory than the main one "
                               "(not measured)");
        if (fn.user[0] && strcmp(fn.user, me_upper) != 0) {
            /* (RO)TE, RONNY's TEST:SYMB, as SYSTEM: NOT WRITE ACCESS (lane 2, nd-lang
             * docs/measurements/short-names-lane2-2026-12-19.md). With write access the copy goes
             * ahead: SYSTEM onto ADA-COMMON's ADA-INST-DD-A00:PROG, RWACD for all, through 317B
             * gave P+1, nothing printed, the file holding the source's 1 page and 2048 bytes,
             * opened once for write, owner and access as before (BUGS.md M221, probe CFADG,
             * MON lane low's boot 4). */
            unsigned tier;
            char rwhy[200];
            if (mon_rights_for_user(path, me_upper, &tier, rwhy, sizeof rwhy) != 0)
                return delete_stop(why, why_max, rwhy);
            if (!(tier & MON_RIGHT_W)) return MON_ERR_NOT_WRITE_ACCESS;
        }
        return 0;
    }
    r = mon_check_sintran_name_dir(spec, &fn, why, why_max);
    if (r == MON_NAME_NOT_MEASURED) return MON_FILE_DELETE_STOP;
    if (r) return r;
    /* The user, whole or short ("(PACK-ONE:RO)Q11:DATA" was RONNY's: NOT DIRECTORY ACCESS; "(S)Q19:DATA":
     * AMBIGUOUS USER NAME; lane 2, short-names-lane2-2026-12-19.md) */
    r = mon_name_owner(&fn, why, why_max);
    if (r < 0) return MON_FILE_DELETE_STOP;
    if (r) return r;                                    /* "(NOUSER)X:DATA": 047B, r3 */
    if (fn.dir[0])
        return delete_stop(why, why_max, "COPY-FILE to a new file in another directory than the main one "
                           "(not measured)");
    if (fn.user[0] && strcmp(fn.user, me_upper) != 0)
        return MON_ERR_NOT_DIRECTORY_ACCESS;            /* "(SYSTEM)NEW5:DATA", r2 */
    if (fn.version > 1u) return delete_stop(why, why_max, "COPY-FILE to a new file with a "
                                            "version (not measured)");
    if (!fn.type[0]) snprintf(fn.type, sizeof fn.type, "SYMB"); /* "NEW7" made NEW7:SYMB, r3 */
    snprintf(sintran, sizeof sintran, "(%s)%s", me_upper, fn.name);
    if (mon_translate_path(sintran, fn.type, path, path_max) != 0)
        return delete_stop(why, why_max, "the file name does not fit a host path");
    /* "NEW1:DATA" and "NEW5:DATA" a second time: FILE ALREADY EXISTS (r3). A name that is
     * only the start of a file there was not measured. */
    if (mon_hf_exists(path)) return MON_ERR_FILE_ALREADY_EXISTS;
    return 0;
}

/* The source of COPY-FILE: the file must be there, no type is :SYMB (ONLY gave "ONLY" NO SUCH
 * FILE NAME with ONLY:DATA there; AB and ABC copied ABCXYZ:SYMB; r2, r3); another user's file
 * needs read access ((RONNY)TEST:SYMB: NOT READ ACCESS; (SYSTEM)HELLO:C copied; r2). */
static int copy_source(const char* spec, const char* me_upper, char* path, size_t path_max,
                       char* why, size_t why_max) {
    SintranFileName fn;
    char me2[SINTRAN_MAX_USER + 1];
    int r = find_existing(spec, 0, "SYMB", false, &fn, me2, path, path_max, why, why_max);
    if (r) return r;
    if (fn.user[0] && strcmp(fn.user, me_upper) != 0) {
        unsigned tier;
        char rwhy[200];
        if (mon_rights_for_user(path, me_upper, &tier, rwhy, sizeof rwhy) != 0)
            return delete_stop(why, why_max, rwhy);
        if (!(tier & MON_RIGHT_R)) return MON_ERR_NOT_READ_ACCESS;
    }
    return 0;
}

static int file_pages(const char* path, uint64_t size, MonFileFact* out, char* why, size_t why_max);
static void copy_pages(const char* dpath, const MonFileFact* src_pages, uint64_t src_size);

int mon_file_copy(const char* dest, int dest_new, const char* src, int* bad_side, char* why,
                  size_t why_max) {
    char me_upper[SINTRAN_MAX_USER + 1];
    char dpath[512], spath[512];
    char text[sizeof dpath + 64]; /* also a message that quotes a whole host path */
    int rd, rs, sflag, dflag;
    int r = current_user_upper(me_upper, why, why_max);
    *bad_side = 0;
    if (r) return r;
    rd = copy_destination(dest, dest_new, me_upper, dpath, sizeof dpath, why, why_max);
    if (rd == MON_FILE_DELETE_STOP) return rd;
    rs = copy_source(src, me_upper, spath, sizeof spath, why, why_max);
    if (rs == MON_FILE_DELETE_STOP) return rs;
    /* Both bad: a destination not there (unquoted) with a source whose directory is not entered named the source
     * (lane B on lane 2, probes CPFA-CPFC, 2026-12-23, case 5). Any other pair was not measured. */
    if (rd == MON_ERR_NO_SUCH_FILE_NAME && rs == MON_ERR_DIRECTORY_NOT_ENTERED) { *bad_side = 2; return rs; }
    if (rd && rs) return delete_stop(why, why_max, "COPY-FILE with both names refused (which "
                                     "SINTRAN III names was not measured)");
    if (rd) { *bad_side = 1; return rd; }
    if (rs) { *bad_side = 2; return rs; }
    if (strcmp(dpath, spath) == 0)
        return delete_stop(why, why_max, "COPY-FILE of a file onto itself (not measured)");
    if (file_is_open(dpath) || file_is_open(spath))
        return delete_stop(why, why_max, "COPY-FILE of an open file (not measured)");
    sflag = mon_xat_get_bool(spath, MON_XAT_PARITY_KEY, text, sizeof text);
    if (sflag < 0) return delete_stop(why, why_max, text);
    if (dest_new) {
        /* made as CREATE-FILE makes a new file: its access word and creator */
        r = mon_file_create_empty(dpath, false, text, sizeof text);
        if (r == MON_FILE_CREATE_EXISTS) { *bad_side = 1; return MON_ERR_FILE_ALREADY_EXISTS; }
        if (r) return delete_stop(why, why_max, text);
        dflag = 0;
    } else {
        dflag = mon_xat_get_bool(dpath, MON_XAT_PARITY_KEY, text, sizeof text);
        if (dflag < 0) return delete_stop(why, why_max, text);
    }
    /* Before the bytes change: what the two files were on the host */
    if (file_dates_sync(spath, text, sizeof text) != 0 ||
        file_dates_sync(dpath, text, sizeof text) != 0)
        return delete_stop(why, why_max, text);
    /* The source's pages as FILE-STATISTICS gives them, before anything changes (copy_pages) */
    MonFileFact src_pages;
    MonHostStat sst;
    if (mon_hf_stat(spath, &sst) != 0 || !sst.exists)
        return delete_stop(why, why_max, "COPY-FILE: the source's size is not known");
    if (file_pages(spath, (uint64_t)sst.size, &src_pages, text, sizeof text) != 0)
        return delete_stop(why, why_max, text);
    /* The bytes as they are (the host keeps a flagged file 7-bit on both sides) */
    r = copy_host_bytes(spath, dpath, why, why_max);
    if (r) return r;
    if (mon_xat_host_kept(dpath, text, sizeof text) != 0) return delete_stop(why, why_max, text);
    copy_pages(dpath, &src_pages, (uint64_t)sst.size);
    /* COPY-FILE opened the source for read and the destination for write, one open each (r1 of
     * section 5: FIVE:DATA and the new CP:DATA, then CP:DATA and NEW0:DATA) */
    if (file_dates_opened(spath, true, false, text, sizeof text) != 0 ||
        file_dates_opened(dpath, false, true, text, sizeof text) != 0)
        return delete_stop(why, why_max, text);
    /* ndfs.parity says how the bytes are kept, and every byte of the destination came from the
     * source: the flag goes with them (BUGS.md M50: an empty file flagged at its close stopped
     * the copy of a raw one; lane 2 gave the bytes of the source, nd-lang mon-175b-2026-12-02). */
    if (dflag != sflag &&
        mon_xat_set_bool(dpath, MON_XAT_PARITY_KEY, sflag, text, sizeof text) != 0)
        return delete_stop(why, why_max, text);
    mon_log(MON_LOG_DEBUG, "COPY-FILE: '%s' <- '%s' (%s <- %s)", dest, src, dpath, spath);
    return 0;
}

/* A bare program name also finds a :DOM (mon_file_set_program_dom): off until the host asks. */
static int s_program_dom;
/* A bare program name also finds a :BPUN (mon_file_set_program_bpun): off until the host asks. */
static int s_program_bpun;

void mon_file_set_program_bpun(int on) {
    s_program_bpun = on ? 1 : 0;
}

void mon_file_set_program_dom(int on) {
    s_program_dom = on ? 1 : 0;
}

/* One user and type for the program finder: 1 found (path), 2 more than one fits, 0 none. With exact
 * given, *exact says whether the full name was there (not a shortened fit). */
static int program_fit_x(const char* dir, const char* user, const char* name, const char* type, char* path,
                         size_t path_max, int* exact);
static int program_fit(const char* dir, const char* user, const char* name, const char* type, char* path,
                       size_t path_max) {
    return program_fit_x(dir, user, name, type, path, path_max, NULL);
}
static int program_fit_x(const char* dir, const char* user, const char* name, const char* type, char* path,
                         size_t path_max, int* exact) {
    char sintran[96], host[512], resolved[512];
    int r;
    if (dir && dir[0])
        snprintf(sintran, sizeof sintran, "(%s:%s)%s", dir, user, name);
    else
        snprintf(sintran, sizeof sintran, "(%s)%s", user, name);
    if (mon_translate_path(sintran, type, host, sizeof host) != 0) return 0;
    if (exact) *exact = 0;
    if (mon_hf_exists(host)) {
        snprintf(path, path_max, "%s", host);
        if (exact) *exact = 1;
        return 1;
    }
    r = sintran_resolve_abbrev(host, resolved, sizeof resolved);
    if (r == -47) return 2;
    if (r != 0) return 0;
    snprintf(path, path_max, "%s", resolved);
    return 1;
}

static int find_program_any(const char* spec, char* path, size_t path_max, char* why,
                            size_t why_max) {
    SintranFileName fn;
    char me_upper[SINTRAN_MAX_USER + 1];
    const char* users[2];
    size_t nusers = 0, u;
    int r = current_user_upper(me_upper, why, why_max);
    if (r) return r;
    r = mon_check_sintran_name_dir(spec, &fn, why, why_max);
    if (r == MON_NAME_NOT_MEASURED) return MON_FILE_DELETE_STOP;
    if (r) return r;
    if (fn.version) return delete_stop(why, why_max, "a program name with a version (not measured)");
    if (fn.dir[0]) {
        /* "(DIR:USER)NAME": the named user in that entered directory only (the UE installer is started
         * as (210518C02-EN-01D:FLOPPY-USER)UE-INSTALL-C01 after ENTER-DIRECTORY of its floppy, nd-lang
         * user-environment-2026-12-02.md section 1). Its users are the disc's, not the root's list, so
         * the user is looked for as a folder there. A directory not entered, or a short name for two,
         * at a program name was not measured. */
        MonDirectoryInfo d;
        char folder[512];
        MonHostStat st;
        const int found = mon_directory_find(fn.dir, &d);
        if (found != 0)
            return delete_stop(why, why_max, found == 026 ? "a program name in a directory that is not entered "
                                                            "(its answer there was not measured)"
                                                          : "a program name in a directory that cannot be "
                                                            "looked up, or a short name for two (not measured)");
        /* The user, whole or short, among that directory's users as every command finds it (mon_name_owner): lane 2
         * boot 659 (MLB-ACCSHORT, SYSTEM): (210185:F-U)INST-ACC-100-E:PROG typed at @ after ENTER-DIRECTORY of the
         * floppy ran the installer. A short user that fits two users there (045B), or none (046B), at a program name
         * was not measured. */
        {
            char owhy[200] = "";
            const int ro = mon_name_owner(&fn, owhy, sizeof owhy);
            if (ro == 045)
                return delete_stop(why, why_max, "a program name with a short user that fits two users of the "
                                                 "directory (not measured)");
            if (ro < 0) return delete_stop(why, why_max, owhy);
            if (ro != 0)
                return delete_stop(why, why_max, "a program name with a user the directory does not have "
                                                 "(not measured)");
        }
#ifdef _WIN32
        const char sep = 0x5c; /* the separator mon_translate_path puts between the parts (mon_path.c PATH_SEP) */
#else
        const char sep = 0x2f;
#endif
        snprintf(folder, sizeof folder, "%s%c%s", d.host_root[0] ? d.host_root : mon_config_get_sintran_root(),
                 sep, fn.user);
        if (mon_hf_stat(folder, &st) != 0 || !st.is_dir)
            return delete_stop(why, why_max, "a program name with a user the directory does not have "
                               "(not measured)");
        const char* type = fn.type[0] ? fn.type : "PROG";
        const int res = program_fit(d.name, fn.user, fn.name, type, path, path_max);
        if (res == 0) return MON_ERR_NO_SUCH_FILE_NAME;
        if (res == 2)
            return delete_stop(why, why_max, "a shortened program name that fits more than one file in a "
                               "named directory (not measured)");
        return 0;
    }
    if (fn.user[0]) {
        /* (LANE2)MYPROG and (SYSTEM)FMAC-1408D ran, (RONNY)TEST (only TEST:SYMB) gave NO SUCH
         * FILE NAME (r2, r3): the named user only. */
        /* A user that is not there: 047B NO SUCH USER NAME IN MAIN DIRECTORY, at @ and through 317B (nd-lang probe
         * M2CU, lane2-commands/M2CU.cmds, lane 2 as SYSTEM, 2026-12-22: "(QQNOUSER)ABC") */
        if (!mon_config_get_user_index(fn.user, NULL, NULL))
            return MON_ERR_NO_SUCH_USER_MAIN;
        users[nusers++] = fn.user;
    } else {
        /* The own user, then SYSTEM: MYPR ran the own MYPROG:PROG, FMAC and FMAC-1408D ran
         * SYSTEM's FMAC-1408D:PROG (r1, r3). */
        users[nusers++] = me_upper;
        if (strcmp(me_upper, "SYSTEM") != 0) users[nusers++] = "SYSTEM";
    }
    if (fn.type[0]) {
        /* A type given: that type, of any kind ((SYSTEM)HELLO:C was loaded and gave WRONG
         * FORMAT IN FILE; MYPROG:PROG and FMAC-1408D:PROG ran; ZZ:BPUN was loaded; r2, r3) */
        int hit = -1, res[2] = {0, 0};
        char p[2][512];
        for (u = 0; u < nusers; u++) {
            res[u] = program_fit(NULL, users[u], fn.name, fn.type, p[u], sizeof p[u]);
            if (res[u] && hit < 0) hit = (int)u;
        }
        if (hit < 0) return MON_ERR_NO_SUCH_FILE_NAME;
        if (nusers == 2 && res[0] && res[1])
            return delete_stop(why, why_max, "the name fits a file of the own user and of SYSTEM "
                               "(which SINTRAN III takes was not measured)");
        if (res[hit] == 2) {
            if (hit != 0 || fn.user[0])
                return delete_stop(why, why_max, "a shortened program name that fits more than "
                                   "one file of SYSTEM or of a named user (not measured)");
            return MON_ERR_AMBIGUOUS_FILE_NAME;
        }
        snprintf(path, path_max, "%s", p[hit]);
        return 0;
    }
    {
        /* No type: :PROG first, also SYSTEM's :PROG before the own :BPUN (FMAC-1408D ran
         * SYSTEM's FMAC-1408D:PROG though LANE2 had FMAC-1408D:BPUN; ZZ ran ZZ:PROG, not
         * ZZ:BPUN; r3). MY, with MYPROG:PROG and MYPRO2:PROG, gave AMBIGUOUS FILE NAME (r3).
         * :DOM and other types are not looked at: HELLO and PHELLO (SYSTEM's :DOM, :C ...)
         * and ONLY (ONLY:DATA) gave NO SUCH FILE NAME (r2). */
        int res[2] = {0, 0}, exact[2] = {0, 0};
        char p[2][512];
        int hit = -1;
        for (u = 0; u < nusers; u++) {
            res[u] = program_fit_x(NULL, users[u], fn.name, "PROG", p[u], sizeof p[u], &exact[u]);
            if (res[u] && hit < 0) hit = (int)u;
        }
        if (hit >= 0) {
            /* One :PROG of the own user and several of SYSTEM: the own one (nd-lang run MB65 on
             * lane 2, user USER-ENVIRONMENT: UE-RUN with the own UE-RUN-X:PROG and SYSTEM's
             * UE-RUN-C03:PROG and UE-RUN-NO-B02:PROG ran UE-RUN-X; monb6-2026-12-14.md section 5).
             * The full name of a :PROG of each: the own one (instruction lane on lane 2, 2026-12-23, LANE2
             * with its own FILE-MAN-EN-C00:PROG and SYSTEM's: FILE-MAN-EN-C00 ran the own; nd-lang
             * docs/measurements/nd100-instruction-diffs-2026-12-23.md section 8; ND-60.128.5 p441: the own
             * user first, then SYSTEM). Any other mix of fits in both stops by name. */
            if (nusers == 2 && res[0] && res[1] && !(res[0] == 1 && res[1] == 2) && !(exact[0] && exact[1]))
                return delete_stop(why, why_max, "the name fits a :PROG of the own user and of "
                                   "SYSTEM (which SINTRAN III takes was not measured)");
            if (res[hit] == 2) {
                /* Several :PROG of SYSTEM and none of the own user: AMBIGUOUS FILE NAME, at @ and
                 * through 70B (nd-lang run MB63 on lane 2, user USER-ENVIRONMENT, UE-RUN with
                 * SYSTEM's UE-RUN-C03:PROG and UE-RUN-NO-B02:PROG; UE-MENU-C00's call;
                 * docs/measurements/monb6-2026-12-14.md section 3). The same with (SYSTEM) in
                 * front (run MB64, section 5). Another named user: not measured. */
                if (fn.user[0] && strcasecmp(fn.user, "SYSTEM") != 0)
                    return delete_stop(why, why_max, "a shortened program name that fits more "
                                       "than one :PROG of a named user other than SYSTEM (not measured)");
                return MON_ERR_AMBIGUOUS_FILE_NAME;
            }
            snprintf(path, path_max, "%s", p[hit]);
            return 0;
        }
        /* A :BPUN is not found without its type on SINTRAN III: ZC, with the own ZC:BPUN (and
         * ZC:DOM), gave NO SUCH FILE NAME on lane 2 (nd-lang
         * docs/measurements/bare-name-dom-2026-12-09.md). The owner's extension, NOT SINTRAN III's
         * behaviour (owner, 2026-12-09: "find and execute :DOM files also. in addition to prog and
         * bpun"): when the host asked for it (mon_file_set_program_bpun), a NAME:BPUN is looked for
         * here, after every :PROG, in the same folders, order and shortening as :PROG. */
        if (s_program_bpun) {
            hit = -1;
            for (u = 0; u < nusers; u++) {
                res[u] = program_fit(NULL, users[u], fn.name, "BPUN", p[u], sizeof p[u]);
                if (res[u] && hit < 0) hit = (int)u;
            }
            if (hit >= 0) {
                if (nusers == 2 && res[0] && res[1])
                    return delete_stop(why, why_max, "the name fits a :BPUN of the own user and of "
                                       "SYSTEM (the same open case as for :PROG)");
                if (res[hit] == 2) {
                    if (hit != 0 || fn.user[0])
                        return delete_stop(why, why_max, "a shortened program name that fits more "
                                           "than one :BPUN of SYSTEM or of a named user (the same "
                                           "open case as for :PROG)");
                    return MON_ERR_AMBIGUOUS_FILE_NAME;
                }
                snprintf(path, path_max, "%s", p[hit]);
                return 0;
            }
        }
        /* A sintranx addition, NOT SINTRAN III's own behaviour (owner, 2026-12-04): where SINTRAN
         * says NO SUCH FILE NAME, a NAME:SNX (a .snx program, sintranx) runs, looked for in the
         * same folders and the same order of folders as :PROG, with the same answers for a
         * shortened name. :DOM still needs its type. */
        hit = -1;
        for (u = 0; u < nusers; u++) {
            res[u] = program_fit(NULL, users[u], fn.name, "SNX", p[u], sizeof p[u]);
            if (res[u] && hit < 0) hit = (int)u;
        }
        if (hit >= 0) {
            if (nusers == 2 && res[0] && res[1])
                return delete_stop(why, why_max, "the name fits a :SNX of the own user and of "
                                   "SYSTEM (the same open case as for :PROG)");
            if (res[hit] == 2) {
                if (hit != 0 || fn.user[0])
                    return delete_stop(why, why_max, "a shortened program name that fits more "
                                       "than one :SNX of SYSTEM or of a named user (the same "
                                       "open case as for :PROG)");
                return MON_ERR_AMBIGUOUS_FILE_NAME;
            }
            snprintf(path, path_max, "%s", p[hit]);
            return 0;
        }
        /* The owner's extension, NOT SINTRAN III's behaviour (owner, 2026-12-09: "command parser
         * should find and execute :DOM files also"): on SINTRAN III a :DOM runs through the ND-500
         * monitor (ND NAME), and a bare name never finds one (HELLO and PHELLO, SYSTEM's :DOM, gave
         * NO SUCH FILE NAME on lane 2, nd-lang docs/measurements/sintran-commands-2026-12-02.md
         * section 3; also the own KEYD:DOM, a shortened QWD for QWDOMA:DOM, and ZB with ZB:PROG
         * ran the :PROG, docs/measurements/bare-name-dom-2026-12-09.md). Only where the lookup above would answer NO SUCH FILE NAME, and only when the
         * host asked for it (mon_file_set_program_dom; sintranx, which runs a :DOM on nd500x), a
         * NAME:DOM is looked for in the same folders, the same order of folders and with the same
         * answers for a shortened name as :PROG. So every :PROG, of the own user or of SYSTEM, and
         * every :SNX comes first. */
        if (!s_program_dom) return MON_ERR_NO_SUCH_FILE_NAME;
        hit = -1;
        for (u = 0; u < nusers; u++) {
            res[u] = program_fit(NULL, users[u], fn.name, "DOM", p[u], sizeof p[u]);
            if (res[u] && hit < 0) hit = (int)u;
        }
        if (hit >= 0) {
            if (nusers == 2 && res[0] && res[1])
                return delete_stop(why, why_max, "the name fits a :DOM of the own user and of "
                                   "SYSTEM (the same open case as for :PROG)");
            if (res[hit] == 2) {
                if (hit != 0 || fn.user[0])
                    return delete_stop(why, why_max, "a shortened program name that fits more "
                                       "than one :DOM of SYSTEM or of a named user (the same "
                                       "open case as for :PROG)");
                return MON_ERR_AMBIGUOUS_FILE_NAME;
            }
            snprintf(path, path_max, "%s", p[hit]);
            return 0;
        }
        return MON_ERR_NO_SUCH_FILE_NAME;
    }
}

/* A program name of a named user with no pages reserved (no directory part), not found: boot 177 (lane 2, base8,
 * SYSTEM; WSL ~/mlow-keep/b177-session.log) typed (FLOPPY-USER)IN-FORT-XX-K02 at @ with PACK-ONE's FLOPPY-USER at
 * 0 pages and no files, and SINTRAN III printed NO SPACE IN DEFAULT DIRECTORIES, the rule LIST-FILES and the opens
 * follow (GDEFD gives 073B when no entered directory has pages for the user; BUGS M170). The same user holding files
 * was not measured (MLB-FLU0): it stops by name rather than give either answer (BUGS M239). */
int mon_file_find_program(const char* spec, char* path, size_t path_max, char* why,
                          size_t why_max) {
    const int r = find_program_any(spec, path, path_max, why, why_max);
    SintranFileName fn;
    char cwhy[200];
    MonFileListEntry one[1];
    size_t count = 0;
    if (r != MON_ERR_NO_SUCH_FILE_NAME) return r;
    if (mon_check_sintran_name_dir(spec, &fn, cwhy, sizeof cwhy) != 0 || fn.dir[0] || !fn.user[0]) return r;
    if (!mon_config_user_has_no_pages(fn.user)) return r;
    /* One entry is enough: a second file makes mon_file_list refuse, which also means "holds files". */
    if (mon_file_list(fn.user, "", "", one, 1u, &count, cwhy, sizeof cwhy) == 0 && count == 0u)
        return MON_ERR_NO_SPACE_DEFAULT_DIR;
    return delete_stop(why, why_max, "a program name that is no file of a user with no pages reserved who holds "
                       "files (not measured)"); /* BUGS M239 */
}

/* ------------------------------------------------------------------
 * mon_file_info: what SINTRAN III keeps about a file (FILE-STATISTICS, lane 2, nd-lang
 * docs/measurements/sintran-commands-2026-12-02.md section 5).
 * ------------------------------------------------------------------ */

static MonFileFact fact_known(uint32_t value) {
    MonFileFact f = {MON_FACT_KNOWN, value, NULL};
    return f;
}

static MonFileFact fact_unknown(const char* why) {
    MonFileFact f = {MON_FACT_UNKNOWN, 0u, why};
    return f;
}

/* The pages of the file at path as FILE-STATISTICS gives them (out); size is the host file's bytes. -1 and why when a
 * side file cannot be read. */
static int file_pages(const char* path, uint64_t size, MonFileFact* out, char* why, size_t why_max) {
    uint32_t v = 0, flags = 0;
    int r = mon_xat_get_u32(path, MON_XAT_FILE_TYPE_FLAGS_KEY, &flags, why, why_max);
    if (r < 0) return -1;
    /* The side file's count: a contiguous file's pages, or an indexed file's as kept at its close
     * (store_written_pages) or by COPY-FILE (copy_pages); marked as not known when a write left a page out */
    r = mon_xat_get_u32(path, MON_XAT_PAGES_IN_FILE_KEY, &v, why, why_max);
    if (r < 0) return -1;
    /* An indexed file's count holds only while the host file is as ndmonlib's last write left it: a count that came
     * with a file copied off a pack, or a file changed on the host since, says nothing about its pages now */
    if (r == 1 && !(flags & FILETYPE_CONTIGUOUS) && !mon_xat_host_unchanged(path)) r = 0;
    const int no_page_yet = mon_xat_get_bool(path, MON_XAT_NO_PAGE_YET_KEY, why, why_max);
    if (no_page_yet < 0) return -1;
    uint32_t dpages = 0;
    const int on_disc = disc_pages(path, &dpages, why, why_max);
    if (on_disc < 0) return -1;
    if (on_disc == 1)
        /* a file on a mounted disc: the pages its entry holds, any type */
        *out = fact_known(dpages);
    else if (r == 1 && size <= (uint64_t)v * SINTRAN_PAGE_SIZE)
        *out = fact_known(v);
    else if (r == 0 && no_page_yet == 1 && size == 0u && !(flags & FILETYPE_CONTIGUOUS))
        /* made here, never opened for write nor edited on the host, and empty: no page (QQF1:DATA after an open
         * for read showed 0 PAGES , 0 BYTES IN FILE; ue-installer-commands-lane2-2026-12-21.md section 5.12) */
        *out = fact_known(0u);
    else if (r == 1 && (flags & FILETYPE_CONTIGUOUS))
        *out = fact_unknown("the host file is longer than the pages the contiguous file was "
                            "made with");
    else if (r == 1)
        *out = fact_unknown("the host file is longer than the pages kept for the indexed file");
    else
        *out = fact_unknown("the pages of an indexed file are not kept");
    return 0;
}

/* COPY-FILE onto an indexed file: the pages the copy holds. Lane 2 (NOTIS lane, boot 389, the NOTIS-DS D04 installer's
 * COPY-FILE (SYSTEM)DS-SERVICE-D04:PROG <- (NOTIS)DS-SERVICE-D04:PROG, WSL ~/mlow-keep/b389-transcript.txt lines
 * 234-243): the copy showed 84 PAGES , 172032 BYTES IN FILE, as its source (84 pages, no hole: 172032 bytes fill 84).
 * Kept only for that case: a source whose pages are known and are its bytes rounded up. Whether SINTRAN III counts the
 * pages it writes or takes the source's count is NOT VALIDATED (for a source with no hole both give the same); a
 * source with a hole, more pages than its bytes fill, or pages not known leaves the copy's pages not known (BUGS
 * M246). As for any write, an indexed file never loses pages (store_written_pages). */
static void copy_pages(const char* dpath, const MonFileFact* src_pages, uint64_t src_size) {
    char why[1300];
    uint32_t flags = 0, old = 0;
    /* no type word yet: indexed, as CREATE-FILE makes a file (store_written_pages does the same) */
    const int rf = mon_xat_get_u32(dpath, MON_XAT_FILE_TYPE_FLAGS_KEY, &flags, why, sizeof why);
    if (rf < 0 || (rf == 1 && !(flags & FILETYPE_INDEXED))) return;
    if (src_pages->state != MON_FACT_KNOWN ||
        (uint64_t)src_pages->value != (src_size + SINTRAN_PAGE_SIZE - 1u) / SINTRAN_PAGE_SIZE)
        return;
    if (mon_xat_get_bool(dpath, MON_XAT_PAGE_LEFT_OUT_KEY, why, sizeof why) != 0) return;
    const int ro = mon_xat_get_u32(dpath, MON_XAT_PAGES_IN_FILE_KEY, &old, why, sizeof why);
    if (ro < 0) return;
    uint32_t pages = src_pages->value;
    if (ro == 1 && old > pages) pages = old;
    if ((rf == 0 && mon_xat_set_u32(dpath, MON_XAT_FILE_TYPE_FLAGS_KEY, FILETYPE_INDEXED, why, sizeof why) != 0) ||
        mon_xat_set_u32(dpath, MON_XAT_PAGES_IN_FILE_KEY, pages, why, sizeof why) != 0)
        mon_log(MON_LOG_WARN, "COPY-FILE: the pages of '%s' not kept: %s", dpath, why);
}

/* A date key: the word, MON_FACT_NEVER for 0, unknown when the side file has no such key. */
static int fact_date(const char* path, const char* key, MonFileFact* f, char* why, size_t why_max) {
    uint32_t v = 0;
    const int r = mon_xat_get_u32(path, key, &v, why, why_max);
    if (r < 0) return -1;
    if (r == 0) {
        *f = fact_unknown("the file has no such date in its side file (put in by hand and not "
                          "opened yet)");
    } else {
        *f = fact_known(v);
        if (v == 0u) f->state = MON_FACT_NEVER;
    }
    return 0;
}

/* 1 when the file is open for writing in any session. */
static int file_is_open_for_write(const char* path) {
    const MonOpenFile* o = share_of_path(path);
    return o && o->writers != 0u;
}

/* The host path of owner's (in capitals) file name_type ("NAME:TYPE" in full), in any case of
 * letters as mon_file_list lists them. 0; MON_ERR_NO_SUCH_FILE_NAME; -1 when it does not fit. */
static int info_host_path(const char* owner, const char* name_type, char* path, size_t size) {
    char sintran[64], dir[512], found[512], have[100];
    const char* colon = strchr(name_type, ':');
    if (!colon) return MON_ERR_NO_SUCH_FILE_NAME;
    snprintf(sintran, sizeof sintran, "(%s)%.*s", owner, (int)(colon - name_type), name_type);
    if (mon_translate_path(sintran, colon + 1, path, size) != 0) return -1;
    if (!mon_hf_exists(path)) {
        const char* sep = host_last_separator(path);
        const size_t dlen = sep ? (size_t)(sep - path) : 0u;
        MonHostName* hn = NULL;
        size_t hn_n = 0, hi;
        int hit = 0;
        snprintf(dir, sizeof dir, "%.*s", (int)dlen, path);
        if (sep) (void)mon_hf_names(dir, &hn, &hn_n); /* none: no file found */
        for (hi = 0; !hit && hi < hn_n; hi++) {
            const char* const dname = hn[hi];
            if (dname[0] == '.' || mon_xat_is_side_file(dname)) continue;
            if ((size_t)snprintf(found, sizeof found, "%s/%s", dir, dname) >= sizeof found) continue;
            hit = host_name_type(found, have, sizeof have) && strcasecmp(have, name_type) == 0;
        }
        mon_hf_names_free(hn);
        if (!hit) return MON_ERR_NO_SUCH_FILE_NAME;
        if ((size_t)snprintf(path, size, "%s", found) >= size) return -1;
    }
    return 0;
}

/* mon_file_info; check_rights 0 skips the read-access test for a file of another user (MON 215B
 * from SYSTEM: lane 2 gave SYSTEM RONNY's TEST:SYMB, access 1777B with no public letter, nd-lang
 * probe MONWE row c; the manual: only SYSTEM gets the entry of a file it has no access to). */
static int file_info(const char* user, const char* name_type, int check_rights, MonFileInfo* out,
                     char* why, size_t why_max);

int mon_file_info(const char* user, const char* name_type, MonFileInfo* out, char* why,
                  size_t why_max) {
    return file_info(user, name_type, 1, out, why, why_max);
}

static int file_info(const char* user, const char* name_type, int check_rights, MonFileInfo* out,
                     char* why, size_t why_max) {
    char me_upper[SINTRAN_MAX_USER + 1], owner[SINTRAN_MAX_USER + 1];
    char path[512], text[1300];
    const char* colon = name_type ? strchr(name_type, ':') : NULL;
    unsigned di, ui, oi;
    uint32_t v = 0;
    size_t k;
    struct stat st;
    int r = current_user_upper(me_upper, why, why_max);
    memset(out, 0, sizeof *out);
    if (r) return r;
    if (!user || !user[0] || strlen(user) > SINTRAN_MAX_USER || !colon || colon == name_type ||
        !colon[1] || strchr(colon + 1, ':') || strpbrk(name_type, "();\"/\\.") ||
        colon - name_type > SINTRAN_MAX_NAME || strlen(colon + 1) > SINTRAN_MAX_TYPE)
        return delete_stop(why, why_max, "file information needs a user name and NAME:TYPE in full");
    for (k = 0; user[k]; k++) owner[k] = (char)toupper((unsigned char)user[k]);
    owner[k] = '\0';
    if (!mon_config_get_user_index(owner, NULL, NULL)) return MON_ERR_NO_SUCH_USER_MAIN;

    /* The host file: the name in full, in any case of letters (mon_file_list lists those). */
    r = info_host_path(owner, name_type, path, sizeof path);
    if (r == -1) return delete_stop(why, why_max, "the file name does not fit a host path");
    if (r) return r;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return MON_ERR_NO_SUCH_FILE_NAME;
    if (check_rights && strcmp(owner, me_upper) != 0) {
        unsigned tier;
        if (mon_rights_for_user(path, me_upper, &tier, text, sizeof text) != 0)
            return delete_stop(why, why_max, text);
        if (!(tier & MON_RIGHT_R)) return MON_ERR_NOT_READ_ACCESS;
    }
    if (!mon_config_get_object_index(owner, name_type, &di, &ui, &oi)) {
        snprintf(text, sizeof text, "no object index for (%s)%s in " MON_CONFIG_USER_FILE, owner,
                 name_type);
        return delete_stop(why, why_max, text);
    }
    out->object_index = oi;
    out->version = 1u;

    /* FILE-STATISTICS of a file open for write with W gave the bytes from before the open, and
     * 0 after the close (FIVE:DATA, r2); the host file may have grown already. */
    if (file_is_open_for_write(path))
        out->bytes = fact_unknown("the file is open for writing; SINTRAN III sets the byte count "
                                  "at the close");
    else if ((uint64_t)st.st_size > UINT32_MAX)
        out->bytes = fact_unknown("the host file is larger than a SINTRAN file");
    else
        out->bytes = fact_known((uint32_t)st.st_size);

    /* A contiguous file holds the pages it was made with, whatever its bytes (CONT:DATA: 10 pages
     * with 0 and with 7 bytes). An indexed file keeps the pages it has got: 5000 bytes set to 0
     * by an open with W stayed 3 PAGES (FIVE:DATA, r2), and a file with holes has fewer than its
     * bytes fill. The host file tells neither, so its pages are not known. */
    if (file_pages(path, (uint64_t)st.st_size, &out->pages, text, sizeof text) != 0)
        return delete_stop(why, why_max, text);

    /* A listing stores the dates of a file no SINTRAN program has opened, as its first open would
     * (the same routine, file_dates_sync: the host time 30 years back, read never, opened 0 times,
     * the true host time beside), and they stay from then on. Every listing counts: FILE-STATISTICS,
     * LIST-FILES and the COSMOS file server's directory walk (mon_file_walk_entry) all come here
     * (sintranx BUGS S70, owner's decision 2026-12-09). 215B GetObjectEntry comes here too
     * (mon_file_object_entry_at, closed_entry_open): SINTRAN's 215B only reads the entry (DROBJ 104037B-104410B, L07
     * S3FS, calls ROBJE 055566B and never WOBJE 055750B), and the side file written here holds the values 215B
     * gives, so the guest sees no change. */
    if (file_dates_sync(path, text, sizeof text) != 0) return delete_stop(why, why_max, text);
    if (fact_date(path, MON_XAT_DATE_CREATED_KEY, &out->created, text, sizeof text) != 0 ||
        fact_date(path, MON_XAT_LAST_READ_KEY, &out->last_read, text, sizeof text) != 0 ||
        fact_date(path, MON_XAT_LAST_WRITE_KEY, &out->last_written, text, sizeof text) != 0)
        return delete_stop(why, why_max, text);
    /* The true host times, and an edit on the host not yet counted by an open (file_dates_sync) */
    {
        int64_t t = 0;
        const int64_t mtime = (int64_t)st.st_mtime;
        out->host_written.state = MON_FACT_KNOWN;
        out->host_written.value = mtime;
        r = mon_xat_get_time(path, MON_XAT_HOST_WRITTEN_KEY, &t, text, sizeof text);
        if (r < 0) return delete_stop(why, why_max, text);
        if (r && mtime > t && out->last_written.state != MON_FACT_UNKNOWN &&
            !file_is_open_for_write(path))
            out->last_written = fact_known(unix_to_nd_date(st.st_mtime));
        r = mon_xat_get_time(path, MON_XAT_HOST_CREATED_KEY, &t, text, sizeof text);
        if (r < 0) return delete_stop(why, why_max, text);
        if (r) {
            out->host_created.state = MON_FACT_KNOWN;
            out->host_created.value = t;
        } else {
            out->host_created.why = "the side file holds no host time of its making (put in by "
                                    "hand and not opened yet, or made on a pack)";
        }
    }
    r = mon_xat_get_u32(path, MON_XAT_OPEN_COUNT_KEY, &v, text, sizeof text);
    if (r < 0) return delete_stop(why, why_max, text);
    /* No open count in the side file: the file was never opened through SINTRAN (a host file put in
     * and not opened yet; the first open stores the count, counted from 0), so it was opened 0
     * times - owner's decision 2026-12-09. Before it, the COSMOS file server's directory walk ended
     * the conversation at such a file (the walk entry needs the count, record bytes 38-39). */
    out->times_opened = fact_known(r ? v : 0u);
    /* A program load is an open for read too (MYP:PROG, r3: 1 to 2 TIMES and OPENED FOR READ when
     * it was started by its name). A :PROG or :BPUN started from @ is counted by
     * mon_command_program (mon_file_program_loaded; nd-lang
     * docs/measurements/program-load-object-entry-2026-12-09.md). A domain placed on the ND-500
     * (:DOM, or DESC with :PSEG and :DSEG) is counted by mon_file_domain_loaded, which
     * mon_config_set_domain calls (nd-lang docs/measurements/domain-load-object-entry-2026-12-09.md);
     * when that failed, these types are not known. A :LINK file is not opened by placing or running its domain
     * (lane-2 boot 458, row MHR29B: COBOL-85-K01:LINK and HI-B:LINK kept 1 open and their making dates while
     * their :PSEG and :DSEG went 1 up; BUGS.md M48), and neither mon_file_domain_loaded nor nd500x's domain
     * placing reads it, so its count is its real opens, as for any file. */
    {
        const char* uncounted = domain_file_uncounted_why(path);
        if (uncounted) {
            out->last_read = fact_unknown(uncounted);
            out->times_opened = out->last_read;
        }
    }
    return 0;
}

/* ---- COPY-FILE with the other end on another system (mon_file_table.h; BUGS.md M91) ---- */

int mon_file_copy_in(const char* dest, int dest_new, const uint8_t* p, size_t n, char* why,
                     size_t why_max) {
    char me_upper[SINTRAN_MAX_USER + 1];
    char dpath[512];
    char text[sizeof dpath + 64]; /* also a message that quotes a whole host path */
    MonHostFile* outf;
    int r = current_user_upper(me_upper, why, why_max), bad = 0, dflag = 0;
    if (r) return r;
    /* The destination is found or made as the local COPY-FILE does it (mon_file_copy). */
    r = copy_destination(dest, dest_new, me_upper, dpath, sizeof dpath, why, why_max);
    if (r) return r;
    if (file_is_open(dpath)) return delete_stop(why, why_max, "COPY-FILE onto an open file (not measured)");
    if (dest_new) {
        r = mon_file_create_empty(dpath, false, text, sizeof text);
        if (r == MON_FILE_CREATE_EXISTS) return MON_ERR_FILE_ALREADY_EXISTS;
        if (r) return delete_stop(why, why_max, text);
    } else {
        dflag = mon_xat_get_bool(dpath, MON_XAT_PARITY_KEY, text, sizeof text);
        if (dflag < 0) return delete_stop(why, why_max, text);
        /* A file kept 7-bit on the host (ndfs.parity) would take the remote bytes as they came,
         * parity bits and all: what SINTRAN keeps then is not measured. */
        if (dflag) return delete_stop(why, why_max, "COPY-FILE from another system onto a file kept "
                                      "with its parity bit stripped (not measured)");
    }
    if (file_dates_sync(dpath, text, sizeof text) != 0) return delete_stop(why, why_max, text);
    outf = hf_open(dpath, "wb");
    if (!outf) return delete_stop(why, why_max, "the host could not open the destination file");
    if (n && mon_hf_pwrite(outf, 0, p, n) != (long)n) bad = 1;
    if (mon_hf_close(outf) != 0) bad = 1;
    if (bad) return delete_stop(why, why_max, "the host could not write the file's bytes");
    if (mon_xat_host_kept(dpath, text, sizeof text) != 0) return delete_stop(why, why_max, text);
    if (file_dates_opened(dpath, false, true, text, sizeof text) != 0) return delete_stop(why, why_max, text);
    mon_log(MON_LOG_DEBUG, "COPY-FILE: '%s' <- another system, %zu bytes (%s)", dest, n, dpath);
    return 0;
}

int mon_file_copy_out(const char* src, uint8_t** p, size_t* n, char* why, size_t why_max) {
    char me_upper[SINTRAN_MAX_USER + 1];
    char spath[512], text[200];
    int sflag;
    int r = current_user_upper(me_upper, why, why_max);
    *p = NULL;
    *n = 0;
    if (r) return r;
    r = copy_source(src, me_upper, spath, sizeof spath, why, why_max);
    if (r) return r;
    if (file_is_open(spath)) return delete_stop(why, why_max, "COPY-FILE of an open file (not measured)");
    sflag = mon_xat_get_bool(spath, MON_XAT_PARITY_KEY, text, sizeof text);
    if (sflag < 0) return delete_stop(why, why_max, text);
    if (sflag) return delete_stop(why, why_max, "COPY-FILE to another system of a file kept with its "
                                  "parity bit stripped (which bytes go out is not measured)");
    if (file_dates_sync(spath, text, sizeof text) != 0) return delete_stop(why, why_max, text);
    if (mon_file_host_load(spath, 64u * 1024u * 1024u, p, n) != 0)
        return delete_stop(why, why_max, "the host could not read the source file (or it is over 64 MB)");
    if (file_dates_opened(spath, true, false, text, sizeof text) != 0) {
        free(*p);
        *p = NULL;
        return delete_stop(why, why_max, text);
    }
    return 0;
}

/* One walk entry is one 32-bit date: KNOWN its value, NEVER 0, UNKNOWN a stop. */
static int walk_date(const MonFileFact* f, const char* what, uint32_t* out, char* why, size_t why_max) {
    if (f->state == MON_FACT_KNOWN) {
        *out = f->value;
        return 0;
    }
    if (f->state == MON_FACT_NEVER) {
        *out = 0u;
        return 0;
    }
    snprintf(why, why_max, "the walk entry's %s: %s", what, f->why ? f->why : "not known");
    return -1;
}

int mon_file_host_pages(const char* path, uint32_t* pages, char* why, size_t why_max) {
    MonHostStat st;
    uint32_t flags = 0, v = 0;
    int r = mon_xat_get_u32(path, MON_XAT_FILE_TYPE_FLAGS_KEY, &flags, why, why_max);
    if (r < 0) return -1;
    /* A file with no flags is indexed, as the file layer opens it (object_entry_init_file). */
    if (r == 0) flags = FILETYPE_INDEXED;
    r = mon_xat_get_u32(path, MON_XAT_PAGES_IN_FILE_KEY, &v, why, why_max);
    if (r < 0) return -1;
    if (r == 1) {
        *pages = v;
        return 0;
    }
    /* A file on an entered disc image keeps no ndfs.pages_in_file (the host refuses it there: it is
     * ndmonlib's own count, held against the USERS.JSON quota); its object entry's pages come as
     * ndfs.disc_pages_in_file (sintranx sx_discs.c). Those are the pages the file holds on the disc, the
     * same count for a contiguous file. App lane 2026-12-27: COBOL-1B-H03PRE:BRF on the ND-COBOL floppy. */
    r = mon_xat_get_u32(path, MON_XAT_DISC_PAGES_KEY, &v, why, why_max);
    if (r < 0) return -1;
    if (r == 1) {
        *pages = v;
        return 0;
    }
    if (!(flags & FILETYPE_INDEXED)) {
        snprintf(why, why_max, "%s: a file that is not indexed with no pages in its side file", path);
        return -1;
    }
    if (mon_hf_stat(path, &st) != 0 || !st.exists || st.size > UINT32_MAX) {
        snprintf(why, why_max, "%s: the host file's size is not known", path);
        return -1;
    }
    *pages = (uint32_t)((st.size + SINTRAN_PAGE_SIZE - 1u) / SINTRAN_PAGE_SIZE);
    return 0;
}

int mon_file_store_pages(const char* path, char* why, size_t why_max) {
    MonHostStat st;
    uint32_t flags = 0;
    long pages;
    int r = mon_xat_get_u32(path, MON_XAT_FILE_TYPE_FLAGS_KEY, &flags, why, why_max);
    if (r < 0) return -1;
    /* A file that is not indexed keeps the pages it was made with. */
    if (r == 1 && !(flags & FILETYPE_INDEXED)) return 0;
    if (mon_hf_stat(path, &st) != 0 || !st.exists || st.size > UINT32_MAX) {
        snprintf(why, why_max, "%s: the host file's size is not known", path);
        return -1;
    }
    pages = (long)((st.size + SINTRAN_PAGE_SIZE - 1u) / SINTRAN_PAGE_SIZE);
    return mon_xat_set_number(path, MON_XAT_PAGES_IN_FILE_KEY, pages, why, why_max) != 0 ? -1 : 0;
}

int mon_file_pages_used(uint32_t* pages, char* why, size_t why_max) {
    char name[SINTRAN_MAX_USER + 1], probe[128], host[512], dir[512], path[1024];
    uint64_t sum = 0;
    for (size_t at = 0; mon_config_get_user_at(at, name, sizeof name) == 1; at++) {
        const char* sep;
        MonHostName* hn = NULL;
        size_t hn_n = 0, hi;
        snprintf(probe, sizeof probe, "(%s)X", name);
        if (mon_translate_path(probe, "X", host, sizeof host) != 0) {
            snprintf(why, why_max, "the folder of user %s does not fit a host path", name);
            return -1;
        }
        sep = host_last_separator(host);
        if (!sep || (size_t)(sep - host) >= sizeof dir) {
            snprintf(why, why_max, "the folder of user %s does not fit a host path", name);
            return -1;
        }
        memcpy(dir, host, (size_t)(sep - host));
        dir[sep - host] = '\0';
        if (mon_hf_names(dir, &hn, &hn_n) != 0) continue; /* a user with no folder has no files */
        for (hi = 0; hi < hn_n; hi++) {
            const char* const dname = hn[hi];
            uint32_t p = 0;
            /* the host files mon_file_list takes as SINTRAN files: not hidden, not a side file,
             * with a type */
            if (dname[0] == '.' || mon_xat_is_side_file(dname) || !strrchr(dname, '.')) continue;
            snprintf(path, sizeof path, "%s/%s", dir, dname);
            if (mon_file_host_pages(path, &p, why, why_max) != 0) {
                mon_hf_names_free(hn);
                return -1;
            }
            sum += p;
        }
        mon_hf_names_free(hn);
    }
    if (sum > UINT32_MAX) {
        snprintf(why, why_max, "the pages of all files are more than 32 bits hold");
        return -1;
    }
    *pages = (uint32_t)sum;
    return 0;
}

/* The 42-byte directory entry of directory index 0, the one directory of the file layer: what MON
 * 244B GetDirEntry (ND-100 and ND-500 entries) and the COSMOS file server's remote GetDirEntry both
 * give, so both answer the same (one SINTRAN operation, one routine). The layout is the one lane 2
 * gave (nd-lang probe MONWE row e, docs/measurements/nd100-calling-forms-batch4-2026-12-09.md) and the
 * real D100 sent in the FA reply (libxmsg extras/tests/vectors/fa_stat_d102_d100.h); the values are
 * the owner's decision (2026-12-09, BUGS.md M90 and M105):
 *  - bytes 0-9, the head (D0 01 02 40 00 00 05 40 00 00 from the real D100), 0;
 *  - bytes 10-25 the name PACK-ONE' (the file layer's one directory), the rest of the field 0;
 *  - bytes 26-37, the object, user and bit file pointers, 0: the host has no such files;
 *  - bytes 38-41, the unreserved pages, a ceiling of 1 GB (524288 pages of 2048 bytes) less the
 *    pages all files of the root hold (mon_file_pages_used), high word first.
 * The File-User reads only the name (NDInsight SINTRAN/XMSG/DOC/CARVE-FA-GETDIRENTRY-CLIENT-USE-2026-12-09.md
 * section 7). 0; -1 a directory index other than 0; -2 the pages the files hold are not known (why
 * set); -3 the files hold more than the ceiling. */
int mon_file_directory_entry(uint32_t index, uint8_t entry[MON_FILE_DIR_ENTRY_BYTES], char* why, size_t why_max) {
    static const char name[] = "PACK-ONE'";
    uint32_t used = 0;
    if (index != 0u) {
        snprintf(why, why_max, "directory index %u: the file layer has one directory, index 0", (unsigned)index);
        return -1;
    }
    if (mon_file_pages_used(&used, why, why_max) != 0) return -2;
    if (used > MON_FILE_DIR_CEILING_PAGES) {
        snprintf(why, why_max, "the files hold %u pages, more than the 1 GB ceiling", (unsigned)used);
        return -3;
    }
    const uint32_t free_pages = MON_FILE_DIR_CEILING_PAGES - used;
    memset(entry, 0, MON_FILE_DIR_ENTRY_BYTES);
    memcpy(&entry[10], name, sizeof name - 1u);
    entry[38] = (uint8_t)(free_pages >> 24);
    entry[39] = (uint8_t)(free_pages >> 16);
    entry[40] = (uint8_t)(free_pages >> 8);
    entry[41] = (uint8_t)free_pages;
    return 0;
}

/* The 64-byte entry of a closed file as the real *FA-SERVER sends it in the directory walk
 * (BUGS.md M90). Every word was compared with the on-disc object entry of the same file (the
 * private D100 copy's disc against the D100 statistics capture, read with ndfs-py). The entry is the object entry as it
 * stands in the object file, but the file pointer: its low 16 bits are 78DAh in every walk entry
 * of both real servers (D102 49 files, D100 255 files and the statistics), its high 16 bits are
 * the stored pointer's (4000h indexed with pages, 0000h otherwise; above 0FFFFh the pages were
 * not seen). What 78DAh is, is not known; it is sent as the real servers sent it.
 *
 * The same entry is MON 215B GetObjectEntry's for a closed file (mon_file_object_entry_at): one
 * routine, closed_entry, builds both. The two differ only in the file pointer's low 16 bits,
 * which the caller gives (pointer_low). */
static int closed_entry(const char* user, const char* name_type, int check_rights, uint16_t pointer_low,
                        uint8_t out[64], char* why, size_t why_max);

int mon_file_walk_entry(const char* user, const char* name_type, uint8_t out[64], char* why,
                        size_t why_max) {
    return closed_entry(user, name_type, 1, 0x78DAu, out, why, why_max);
}

static int closed_entry_open(const char* user, const char* name_type, int check_rights, uint16_t pointer_low,
                             const OpenFileEntry* open_entry, uint8_t out[64], char* why, size_t why_max);

static int closed_entry(const char* user, const char* name_type, int check_rights, uint16_t pointer_low,
                        uint8_t out[64], char* why, size_t why_max) {
    return closed_entry_open(user, name_type, check_rights, pointer_low, NULL, out, why, why_max);
}

/* closed_entry; open_entry: the caller's open of the file when it is open now (215B), else NULL. The open's
 * own words (header bits, current opens) are the caller's to set. */
static int closed_entry_open(const char* user, const char* name_type, int check_rights, uint16_t pointer_low,
                             const OpenFileEntry* open_entry, uint8_t out[64], char* why, size_t why_max) {
    const bool may_be_open = open_entry != NULL;
    MonFileInfo inf;
    char owner[SINTRAN_MAX_USER + 1], path[512], text[300];
    unsigned word = 0, di = 0, ui = 0, oi = 0;
    uint32_t flags = 0, created, read, written, pages, pointer;
    uint16_t header, index;
    const char* colon = strchr(name_type, ':');
    size_t k;
    int r = file_info(user, name_type, check_rights, &inf, why, why_max);
    if (r == MON_FILE_DELETE_STOP) return -1;
    if (r) {
        snprintf(why, why_max, "the walk entry of (%s)%s: the file layer answered %o", user, name_type, (unsigned)r);
        return -1;
    }
    for (k = 0; user[k] && k < SINTRAN_MAX_USER; k++) owner[k] = (char)toupper((unsigned char)user[k]);
    owner[k] = '\0';
    if (info_host_path(owner, name_type, path, sizeof path) != 0)
        return delete_stop(why, why_max, "the walk entry: the host file went away");
    /* Bits 14 (open for write) and the open counts of a file open now: the walk of an open file
     * was not captured. */
    if (!may_be_open && file_is_open(path))
        return delete_stop(why, why_max, "the walk entry of a file that is open: not measured");
    if (!mon_config_get_object_index(owner, name_type, &di, &ui, &oi) || ui > 255u ||
        oi >= MON_CONFIG_OBJECT_BLOCKS_MAX * MON_CONFIG_OBJECT_BLOCK_FILES)
        return delete_stop(why, why_max, "the walk entry: no object index");
    if (mon_rights_of_file(path, &word, text, sizeof text, why, why_max) != 0) return -1;
    r = mon_xat_get_u32(path, MON_XAT_FILE_TYPE_FLAGS_KEY, &flags, text, sizeof text);
    if (r < 0) return delete_stop(why, why_max, text);
    /* A file with no flags is indexed, as the file layer opens it (object_entry_init_file). */
    if (r == 0) flags = FILETYPE_INDEXED;
    if (flags & (FILETYPE_TERMINAL | FILETYPE_PERIPHERAL | FILETYPE_SPOOLING | FILETYPE_MAGTAPE))
        return delete_stop(why, why_max, "the walk entry of a terminal, peripheral, spooling or tape file: not built");
    /* A file open for writing: the bytes from before the open, as FILE-STATISTICS gave them (file_info); 215B on
     * lane 2 gave 0 for a new empty file open for writing (probe MPEG). A file grown since the open was not
     * measured for 215B: a stop by name. */
    /* Written since the open (lane 2, probe M215D, boot 11b 2026-12-25, as SYSTEM, access 0, indexed MW1:SYMB):
     * the bytes word stays the bytes at the open (177777B 177777B, 0 bytes, after 3, 2048 and 2049 bytes written
     * to a new file; 2049 after a new open of that file and 3 more bytes), and the pages are 1 after the first
     * bytes of a file that had none (still 1 at 2049 bytes; the close gave 2), the pages at the open while the
     * bytes stay inside them (2 pages, 3 bytes). Probe M215E (boot 226) on a new file: still 1 page at 2050, 4096,
     * 4097, 6145 and 10241 bytes; the close gave 6. Other sizes and a file that is not indexed: a stop by name. */
    bool open_pages_set = false;
    uint32_t open_pages = 0;
    if (inf.bytes.state != MON_FACT_KNOWN && may_be_open && (open_entry->object_entry.header & HEADER_WRITE_OPEN)) {
        MonHostStat hs;
        uint32_t now = 0;
        if (mon_hf_stat(path, &hs) != 0)
            return delete_stop(why, why_max, "215B of a file open for writing: the host file's size is not known");
        if (mon_file_bytes_in_file((OpenFileEntry*)open_entry, &now) != 0)
            return delete_stop(why, why_max, "215B of a file open for writing: its bytes are not known");
        if (hs.size != (uint64_t)open_entry->bytes_at_open || now != open_entry->bytes_at_open) {
            uint32_t ff = 0, at_open = 0;
            const int rf = mon_xat_get_u32(path, MON_XAT_FILE_TYPE_FLAGS_KEY, &ff, text, sizeof text);
            if (rf < 0) return delete_stop(why, why_max, text);
            if (rf == 1 && !(ff & FILETYPE_INDEXED))
                return delete_stop(why, why_max, "215B of a file that is not indexed, open for writing and written "
                                                 "since the open: not measured");
            const int rp = mon_xat_get_u32(path, MON_XAT_PAGES_IN_FILE_KEY, &at_open, text, sizeof text);
            if (rp < 0) return delete_stop(why, why_max, text);
            if (rp == 0) at_open = (open_entry->bytes_at_open + SINTRAN_PAGE_SIZE - 1u) / SINTRAN_PAGE_SIZE;
            /* A new file: 1 page whatever was written since the open (M215D to 2049 bytes, M215E boot 226 to
             * 10241 bytes) */
            if (at_open == 0u && now >= 1u && now <= 10241u)
                open_pages = 1u;
            else if (at_open != 0u && (uint64_t)now <= (uint64_t)at_open * SINTRAN_PAGE_SIZE)
                open_pages = at_open;
            else
                return delete_stop(why, why_max, "215B of a file open for writing and written past the sizes "
                                                 "measured on SINTRAN III: not measured");
            open_pages_set = true;
        }
        inf.bytes = fact_known(open_entry->bytes_at_open);
    }
    if (inf.bytes.state != MON_FACT_KNOWN) {
        snprintf(why, why_max, "the walk entry's bytes: %s", inf.bytes.why ? inf.bytes.why : "not known");
        return -1;
    }
    if (inf.times_opened.state != MON_FACT_KNOWN) {
        snprintf(why, why_max, "the walk entry's open count: %s", inf.times_opened.why);
        return -1;
    }
    if (walk_date(&inf.created, "creation date", &created, why, why_max) != 0 ||
        walk_date(&inf.last_read, "last read date", &read, why, why_max) != 0 ||
        walk_date(&inf.last_written, "last write date", &written, why, why_max) != 0)
        return -1;
    /* Pages: a file that is not indexed holds the pages it was made with (the side file's
     * pages, all 536 such entries of the D100 disc had a contiguous pointer). An indexed file
     * holds what it was given, which the host file does not tell (34 of 374 indexed files on the
     * D100 disc differ from their bytes rounded up). The owner's rule for a host file
     * (2026-12-09, BUGS.md M90): its side file's pages when it has them (the COSMOS file server
     * stores them when it writes a file), else its bytes rounded up to whole 2048-byte pages, so
     * an empty one holds none (an empty file owns no page, measured with ndtool on a
     * SINTRAN-written pack). mon_file_host_pages has the rule. */
    if (mon_file_host_pages(path, &pages, text, sizeof text) != 0) return delete_stop(why, why_max, text);
    if (open_pages_set) pages = open_pages;
    /* The pointer's high 16 bits: 4000h on an indexed file with pages, 0000h otherwise (above;
     * 215B on lane 2 the same: 040000B on the indexed TEST:SYMB, BACKUP-SERV-I05:PROG and
     * MONWH:MAC, 0 on the contiguous SINTRAN:DATA and MACM-AREA:DATA, probes MONWE and MONWH).
     * The low 16 bits are the caller's. */
    pointer = (((flags & FILETYPE_INDEXED) && pages != 0u) ? 0x40000000u : 0u) | pointer_low;
    /* Bit 15 used, bit 12 written: on all 910 entries of the D100 disc bit 12 was set exactly
     * when the last write date was not 0. */
    header = (uint16_t)(HEADER_USED | (written != 0u ? HEADER_MODIFIED : 0u));
    /* Bit 0: a domain or segment file placed on the ND-500 (lane 2: PHELLO:DOM 110000B to 110001B,
     * AUTOMAKE-500-C00:DOM and LED-B03:PSEG/:DSEG 100000B to 100001B; nd-lang
     * docs/measurements/domain-load-object-entry-2026-12-09.md). What the bit means to SINTRAN III is
     * not known. */
    if (mon_file_held_by_nd500(path)) header |= 1u;
    /* Words 11, 12 and 17 hold the user and the entry within its object block; the block is in bits 15-12 of
     * word 14 (lane 2, probe MONOB: 400B of SYSTEM gave 000000B there and 010000B in word 14; NDInsight
     * OBJECT-ENTRY-CARVE-BYTES-32-35-2026-07-30.md). */
    index = (uint16_t)((ui << 8) | (oi & 0377u));
    memset(out, 0, 64);
    write_be16(&out[0], header);
    /* Name and type end with an apostrophe when shorter than their field (16 and 4 bytes), as
     * SINTRAN'27 and DATA in the captured entries. */
    for (k = 0; k < (size_t)(colon - name_type) && k < 16u; k++) out[2 + k] = (uint8_t)toupper((unsigned char)name_type[k]);
    if (k < 16u) out[2 + k] = 0x27u;
    for (k = 0; colon[1 + k] && k < 4u; k++) out[18 + k] = (uint8_t)toupper((unsigned char)colon[1 + k]);
    if (k < 4u) out[18 + k] = 0x27u;
    write_be16(&out[22], index);
    write_be16(&out[24], index);
    write_be16(&out[26], (uint16_t)word);
    write_be16(&out[28], (uint16_t)(flags | ((oi >> 8) << 12)));
    /* word 17B (30): 0, or what 216B last wrote there (MON_XAT_OBJECT_WORD_17_KEY); bytes 32-33 0 as on 905 of the
     * 910 disc entries (0004h and 0005h on five, not known why); current opens 0 (36) */
    {
        uint32_t w17 = 0;
        const int rw = mon_xat_get_u32(path, MON_XAT_OBJECT_WORD_17_KEY, &w17, text, sizeof text);
        if (rw < 0) return delete_stop(why, why_max, text);
        write_be16(&out[30], (uint16_t)(rw ? w17 : 0u));
    }
    write_be16(&out[34], index);
    write_be16(&out[38], (uint16_t)inf.times_opened.value);
    write_be32(&out[40], created);
    write_be32(&out[44], read);
    write_be32(&out[48], written);
    write_be32(&out[52], pages);
    write_be32(&out[56], inf.bytes.value - 1u);
    write_be32(&out[60], pointer);
    return 0;
}

/* MON 215B GetObjectEntry of a file found by its index, measured on lane 2 as SYSTEM (nd-lang
 * probes MONWE rows a-d and MONWH, docs/measurements/nd100-calling-forms-batch4-2026-12-09.md):
 *  - object 400B and 777B: 305B Object index too large (the index is one byte, as in the
 *    entry's words 11, 12 and 17);
 *  - directory 1, a user index with no user (11B), an index past the user's last file (SYSTEM
 *    200B and 377B, UTILITY 3, RONNY 1) and a user with no files (TEST): 247B Object entry not
 *    used. An index with no file below the user's last one is the same answer by the manual's
 *    name of 247B (no such gap was on the pack);
 *  - a file: its object entry, for SYSTEM also of a file it has no access to (RONNY's TEST:SYMB,
 *    access 1777B). The entry is closed_entry's, the one the COSMOS file server sends in its
 *    directory walk, but for the file pointer's low 16 bits: the real ones are the file's place on
 *    the disc (000001B, 000100B, 045570B, 043260B, 041535B on lane 2), which a host file does not
 *    have; 0 is given (BUGS.md M108).
 * Not measured, so a stop by name (MON_FILE_DELETE_STOP, why set): a caller other than SYSTEM, a
 * directory index above 1, a file that is open. */
/* The user and the file ("NAME:TYPE") of object_index of user_index in directory 0, as 215B and
 * 273B find them (both measured on lane 2 as SYSTEM: probes MONWE, MONWH, MONRL): every file of
 * the user, so a caller other than SYSTEM is the call's own check. 0 with owner and found set;
 * MON_ERR_OBJECT_ENTRY_NOT_USED for no user at the index, a user with no folder, or no file at the
 * index; MON_FILE_DELETE_STOP with why set when the object numbers cannot be read. call names the
 * call in a stop. */
/* Whether object_index (block * 400B + entry) lies in an object block the user at user_index of directory 0 has
 * (USERS.JSON "ndfs.object_blocks", 1 when absent). 0 for another directory, no user there, or a bad count. */
static int object_index_in_blocks(unsigned dir_index, unsigned user_index, unsigned object_index) {
    char uname[SINTRAN_MAX_USER + 1];
    unsigned blocks = 0;
    if (dir_index != 0u || mon_config_get_user_name(0u, user_index, uname, sizeof uname) != MON_USER_NAME_FOUND) return 0;
    if (!mon_config_get_object_blocks(uname, &blocks)) return 0;
    return (object_index >> 8) < blocks;
}

static int file_at_index(unsigned user_index, unsigned object_index, char owner[SINTRAN_MAX_USER + 1],
                         char found[100], const char* call, char* why, size_t why_max) {
    char name[SINTRAN_MAX_USER + 1];
    char probe[128], host[512], dir[512], path[1024], name_type[100], text[300];
    const char* sep;
    MonHostName* hn = NULL;
    size_t hn_n = 0, hi;
    unsigned di, ui, oi;
    size_t at;

    /* The user of the index */
    owner[0] = '\0';
    found[0] = '\0';
    for (at = 0; mon_config_get_user_at(at, name, sizeof name) == 1; at++) {
        if (mon_config_get_user_index(name, &di, &ui) && di == 0u && ui == user_index) {
            snprintf(owner, SINTRAN_MAX_USER + 1, "%s", name);
            break;
        }
    }
    if (!owner[0]) return MON_ERR_OBJECT_ENTRY_NOT_USED;

    /* The user's file of the index, as mon_file_list finds the files (but every file: SYSTEM
     * gets them all) */
    snprintf(probe, sizeof probe, "(%s)X", owner);
    if (mon_translate_path(probe, "X", host, sizeof host) != 0)
        return delete_stop(why, why_max, "the user folder does not fit a host path");
    sep = host_last_separator(host);
    if (!sep || (size_t)(sep - host) >= sizeof dir)
        return delete_stop(why, why_max, "the user folder does not fit a host path");
    memcpy(dir, host, (size_t)(sep - host));
    dir[sep - host] = '\0';
    if (mon_hf_names(dir, &hn, &hn_n) != 0) return MON_ERR_OBJECT_ENTRY_NOT_USED; /* a user with no folder has no files */
    if (number_unnumbered_files(owner, dir, NULL) != 0) {
        mon_hf_names_free(hn);
        snprintf(text, sizeof text, "%s: no object index for a file of %s: " MON_CONFIG_USER_FILE
                 " could not be read or written", call, owner);
        return delete_stop(why, why_max, text);
    }
    /* every file has its number now: one reading of USERS.JSON gives them all (IndexTable) */
    IndexTable held;
    if (!index_table_load(owner, &held)) {
        mon_hf_names_free(hn);
        snprintf(text, sizeof text, "%s: no object index for a file of %s: " MON_CONFIG_USER_FILE
                 " could not be read", call, owner);
        return delete_stop(why, why_max, text);
    }
    (void)di;
    (void)ui;
    for (hi = 0; hi < hn_n; hi++) {
        const char* const dname = hn[hi];
        const IndexEntry* got;
        if (dname[0] == '.' || mon_xat_is_side_file(dname) || !strrchr(dname, '.')) continue;
        if ((size_t)snprintf(path, sizeof path, "%s/%s", dir, dname) >= sizeof path) continue;
        if (!host_name_type(path, name_type, sizeof name_type)) continue;
        got = index_table_find(&held, name_type);
        if (got) oi = got->index;
        if (!got) {
            free(held.e);
            mon_hf_names_free(hn);
            snprintf(text, sizeof text, "%s: no object index for (%s)%s in " MON_CONFIG_USER_FILE, call, owner,
                     name_type);
            return delete_stop(why, why_max, text);
        }
        if (oi == object_index) {
            snprintf(found, 100, "%s", name_type);
            break;
        }
    }
    free(held.e);
    mon_hf_names_free(hn);
    return found[0] ? 0 : MON_ERR_OBJECT_ENTRY_NOT_USED;
}

int mon_file_object_entry_at(unsigned dir_index, unsigned user_index, unsigned object_index, uint8_t out[64],
                             char* why, size_t why_max) {
    char me_upper[SINTRAN_MAX_USER + 1], owner[SINTRAN_MAX_USER + 1];
    char path[1024], found[100], text[300];
    int r = current_user_upper(me_upper, why, why_max);
    if (r) return r;
    /* Past 0377B the index is block * 400B + entry (lane 2, probe MONOB, nd-lang
     * docs/measurements/user-file-limit-2026-12-18.md: SYSTEM with 2 blocks, 400B its first file of block 1, 777B
     * 247B, 1000B and 7777B 305B): 305B for a block the user was not given. A user index with no user was not
     * measured past 0377B: 305B as before (MONWH j: 400B of SYSTEM with one block). */
    if (object_index > 0377u && !object_index_in_blocks(dir_index, user_index, object_index))
        return MON_ERR_OBJECT_INDEX_TOO_LARGE;
    if (dir_index == 1u) return MON_ERR_OBJECT_ENTRY_NOT_USED;
    if (dir_index != 0u) return delete_stop(why, why_max, "215B of a directory index above 1: not measured");
    r = file_at_index(user_index, object_index, owner, found, "215B", why, why_max);
    if (r) return r;
    if (info_host_path(owner, found, path, sizeof path) != 0)
        return delete_stop(why, why_max, "215B: the host file went away");
    /* A caller other than SYSTEM (nd-lang probe MOTHU as user LANE2, lane2-commands OTH1 and OTH3,
     * docs/measurements/215b-105b-other-user-2026-12-18.md): its own files, free entries (247B) and indexes past
     * its blocks (305B) as SYSTEM gets them; another user's file whose tier for the caller has no letter gives
     * 111B NOT READ ACCESS (SINTRAN:DATA public none, (RONNY)TEST:SYMB public none and friends only), public W
     * only and public R only the entry. SYSTEM gets every file (MONWE c). */
    if (strcmp(me_upper, "SYSTEM") != 0 && strcmp(me_upper, owner) != 0) {
        unsigned tier = 0;
        char rwhy[200];
        if (mon_rights_for_user(path, me_upper, &tier, rwhy, sizeof rwhy) != 0) {
            snprintf(why, why_max, "215B of (%s)%s: the file's rights: %s", owner, found, rwhy);
            return MON_FILE_DELETE_STOP;
        }
        /* No R and no W: 111B - no letter, and public A only, C only and D only (nd-lang lane2-commands ACD1, ACD3);
         * a friend's tier counts as the friend's letters allow (ACD2: friend R and the friend's access R gave the
         * entry, the friend's access N 111B), as mon_rights_for_user gives it */
        if ((tier & (MON_RIGHT_R | MON_RIGHT_W)) == 0u) return MON_ERR_NOT_READ_ACCESS;
    }
    /* A file that is open (nd-lang probe MPEG, lane 2 as SYSTEM, docs/measurements/215b-lane2-2026-12-17.md): the
     * closed entry with header bit 0 set, bit 14 too when the open may write, and the current opens (bytes 36-37)
     * 1. Measured: one open, by the caller's own terminal, with access 1 (header 110001B) or 2 (150001B); the
     * times opened (bytes 38-39) counted the open, as the file layer counts it. Not measured, so a stop by name:
     * more than one open, an open of another terminal, other access codes. Whether a file left open by an
     * earlier program of the same terminal (as in test-system round 19) gives the same entry was not measured. */
    /* Another terminal's open (OTH2, OTH4: terminal 39 held the file open for writing): the same words, with
     * the opening terminal's number in the header's low byte - 047B for terminal 39, whose background program
     * is BAK02 (OTH5), and 1 for terminal 1 in MPEG - so the low byte is the terminal, not the program. */
    const MonOpenFile* share = share_of_path(path);
    const OpenFileEntry* own = NULL;
    if (share != NULL) {
        if (share->opens != 1u)
            return delete_stop(why, why_max, "215B of a file open more than once: not measured");
        if (share->last == NULL)
            return delete_stop(why, why_max, "215B of a file whose opening session has ended: not measured");
        for (int i = 0; i < FILE_TABLE_SIZE; i++) {
            const OpenFileEntry* e = &share->last->open_files[i];
            if (e->in_use && e->share == share) own = e;
        }
        if (own == NULL)
            return delete_stop(why, why_max, "215B: the open of the file is in no session's file table");
        /* nd-lang probe MACC (docs/measurements/215b-access-2026-12-18.md): an indexed file opened with codes 0 to 5
         * and 11B; 6, 7 and 10B did not open it (112B, 114B, 102B), 12B-14B gave 104B at the open. */
        if (own->access_mode > 5u && own->access_mode != 011u)
            return delete_stop(why, why_max, "215B of a file open with access code 6, 7, 10B or above 11B: not measured");
    }
    if (closed_entry_open(owner, found, 0, 0u, own, out, text, sizeof text) != 0) {
        snprintf(why, why_max, "215B of (%s)%s: %s", owner, found, text);
        return MON_FILE_DELETE_STOP;
    }
    if (share != NULL) {
        uint16_t header = (uint16_t)((out[0] << 8) | out[1]);
        header = (uint16_t)((header & 0177400u) | (share->last->terminal_no & 0377u));
        /* bit 14: codes 0, 2, 4, 5 and 11B; not 1 and 3 (MACC) */
        if (own->access_mode != 1u && own->access_mode != 3u) header |= HEADER_WRITE_OPEN;
        write_be16(&out[0], header);
        write_be16(&out[36], 1u);
    }
    return 0;
}

/* MON 216B SetObjectEntry, as SINTRAN III's DWOBJ does it (L07 006-S3FS 104410B-104753B, read 2026-12-25), for the
 * caller and the files measured: nd-lang probe M2SOE on lane 2 (MON lane low's boot 41, as SYSTEM, a new empty file
 * made with CREATE-FILE): each word of the entry 215B gave, raised by one and written back, came back from 215B
 * raised in words 15B, 17B, 23B-31B, 34B and 35B, and as it was in words 0 and 13B-37B else; a name raised by one
 * gave 056B. DWOBJ, read:
 * - the name (bytes 2-17) and the type (bytes 18-21) are compared with the file's, each up to its apostrophe
 *   (104636B-104711B): another one is 056B (104766B);
 * - the file's current opens (word 22B, ,X 50B at 104632B) not 0: 105B (carved; M2SOE's open did not reach it);
 * - copied from the caller: word 15B (,X 43B), word 17B (,X 45B), the 7 words 23B-31B (104722B-104730B) and the
 *   double word 34B-35B (,X 62B); of word 0 only bit 020000B, and the caller's bit 010000B clears that bit
 *   (104735B-104753B, mask 157777B).
 * ndmonlib keeps the access (the rights word, mon_rights_set), the open count, three dates and word 17B (the side
 * file), and those are written. It cannot keep the bytes (the host file's size), word 0's bit 020000B, or a
 * modified bit (010000B) other than its last write date gives: a change to any of them stops by name, nothing
 * written. Not measured, so stopped by name: a caller other than SYSTEM, a directory other than 0, an index past
 * 377B, no file at the index, and a remote file. */
int mon_file_set_object_entry_at(unsigned dir_index, unsigned user_index, unsigned object_index, const uint8_t in[64],
                                 char* why, size_t why_max) {
    char me_upper[SINTRAN_MAX_USER + 1], owner[SINTRAN_MAX_USER + 1];
    char path[1024], found[100], text[400];
    uint8_t old[64];
    int r = current_user_upper(me_upper, why, why_max);
    if (r) return r;
    if (strcmp(me_upper, "SYSTEM") != 0) return delete_stop(why, why_max, "216B by a user other than SYSTEM: not measured");
    if (dir_index != 0u) return delete_stop(why, why_max, "216B of a directory index other than 0: not measured");
    if (object_index > 0377u) return delete_stop(why, why_max, "216B of an object index past 377B: not measured");
    r = file_at_index(user_index, object_index, owner, found, "216B", why, why_max);
    if (r == MON_FILE_DELETE_STOP) return r;
    if (r) return delete_stop(why, why_max, "216B of an index with no file: not measured");
    if (info_host_path(owner, found, path, sizeof path) != 0)
        return delete_stop(why, why_max, "216B: the host file went away");
    if (share_of_path(path) != NULL) return MON_ERR_FILE_ALREADY_OPEN;   /* 105B, DWOBJ 104632B-104635B */
    if (closed_entry_open(owner, found, 0, 0u, NULL, old, text, sizeof text) != 0) {
        snprintf(why, why_max, "216B of (%s)%s: %s", owner, found, text);
        return MON_FILE_DELETE_STOP;
    }
    /* the name, then the type, each up to its apostrophe (or the end of its field) */
    for (int f = 0; f < 2; f++) {
        const int at = f == 0 ? 2 : 18, len = f == 0 ? 16 : 4;
        for (int k = 0; k < len; k++) {
            if (in[at + k] != old[at + k]) return MON_ERR_NO_SUCH_FILE_NAME;   /* 056B, DWOBJ 104766B */
            if (old[at + k] == SINTRAN_STRING_END) break;
        }
    }
    const uint16_t h_old = (uint16_t)((old[0] << 8) | old[1]), h_in = (uint16_t)((in[0] << 8) | in[1]);
    if ((h_old ^ h_in) & 020000u)
        return delete_stop(why, why_max, "216B changing the reserved flag of a file (bit 020000B of word 0): not kept here");
    if (memcmp(&in[56], &old[56], 4) != 0)
        return delete_stop(why, why_max, "216B changing the bytes in the file: the host file holds them");
    const uint32_t written = ((uint32_t)in[48] << 24) | ((uint32_t)in[49] << 16) | ((uint32_t)in[50] << 8) | in[51];
    const bool modified = (h_old & HEADER_MODIFIED) && !(h_in & HEADER_MODIFIED);
    if (modified != (written != 0u))
        return delete_stop(why, why_max, "216B: the header's modified bit SINTRAN keeps and the last write date "
                                         "would differ here");
    if (memcmp(&in[26], &old[26], 2) != 0) {
        const unsigned word = (unsigned)((in[26] << 8) | in[27]);
        if (mon_rights_set(path, word, text, sizeof text) != 0)
            return delete_stop(why, why_max, "216B: the access could not be kept");
    }
    /* Word 17B: taken from the caller (DWOBJ ,X 45B) and kept in the side file (M2SOF case 17, boot 128: 0 to 1, and
     * 215B gave 1 after). Only disc files get here: closed_entry_open stops by name on a peripheral file. */
    if (memcmp(&in[30], &old[30], 2) != 0 &&
        mon_xat_set_u32(path, MON_XAT_OBJECT_WORD_17_KEY, (uint32_t)((in[30] << 8) | in[31]), text, sizeof text) != 0)
        return delete_stop(why, why_max, "216B: word 17B could not be kept");
    static const char* const keys[4] = {MON_XAT_OPEN_COUNT_KEY, MON_XAT_DATE_CREATED_KEY, MON_XAT_LAST_READ_KEY,
                                        MON_XAT_LAST_WRITE_KEY};
    for (int k = 0; k < 4; k++) {
        const int at = k == 0 ? 38 : 40 + 4 * (k - 1);
        const uint32_t v = k == 0 ? (uint32_t)((in[38] << 8) | in[39])
                                  : ((uint32_t)in[at] << 24) | ((uint32_t)in[at + 1] << 16) |
                                        ((uint32_t)in[at + 2] << 8) | in[at + 3];
        if (memcmp(&in[at], &old[at], k == 0 ? 2 : 4) == 0) continue;
        if (mon_xat_set_u32(path, keys[k], v, text, sizeof text) != 0)
            return delete_stop(why, why_max, "216B: a date or the open count could not be kept");
    }
    return 0;
}

/* MON 273B GetFileName, measured on lane 2 as SYSTEM (nd-lang probes MPAZ, MONRK, MONRL,
 * docs/measurements/round31-lane2-2026-12-14.md and round32-lane2-2026-12-14.md): the file of the
 * index is found as 215B finds it (file_at_index), also another user's file SYSTEM has no access
 * to ((RONNY)TEST:SYMB), and named "NAME:TYPE;1'" - the host keeps one version - with no user or
 * directory (SINTRAN:DATA;1', SCRATCH01:DATA;1'). 305B for an index above 377B (400B, 7777B);
 * 247B for no file at the index (SYSTEM 200B, 377B), no user (11B) and a user with no files (10B);
 * 026B Directory not entered (not 247B as 215B gives) for directory 1. Not measured, so a stop by name: a caller other
 * than SYSTEM, a directory index above 1. out gets the name and its apostrophe (at most out_max
 * bytes), *out_len their count. */
int mon_file_name_at(unsigned dir_index, unsigned user_index, unsigned object_index, char* out, size_t out_max,
                     size_t* out_len, char* why, size_t why_max) {
    char me_upper[SINTRAN_MAX_USER + 1], owner[SINTRAN_MAX_USER + 1], found[100];
    int n;
    int r = current_user_upper(me_upper, why, why_max);
    if (r) return r;
    if (strcmp(me_upper, "SYSTEM") != 0)
        return delete_stop(why, why_max, "273B from a user other than SYSTEM: not measured");
    /* 305B past the user's object blocks, as 215B (MONOB); measured for 273B with one block only (MONRL 400B). */
    if (object_index > 0377u && !object_index_in_blocks(dir_index, user_index, object_index))
        return MON_ERR_OBJECT_INDEX_TOO_LARGE;
    if (object_index > 0377u)
        return delete_stop(why, why_max, "273B of an object index past the user's first object block: not measured");
    if (dir_index == 1u) return MON_ERR_DIRECTORY_NOT_ENTERED;
    if (dir_index != 0u) return delete_stop(why, why_max, "273B of a directory index above 1: not measured");
    r = file_at_index(user_index, object_index, owner, found, "273B", why, why_max);
    if (r) return r;
    n = snprintf(out, out_max, "%s;1'", found);
    if (n < 0 || (size_t)n >= out_max) return delete_stop(why, why_max, "273B: the name does not fit the buffer");
    *out_len = (size_t)n;
    return 0;
}

/* ------------------------------------------------------------------
 * FILE-STATISTICS: one file's block (mon_file_table.h).
 * ------------------------------------------------------------------ */

/* The type texts of FILST (006-S3FS 156247B-156365B, the texts inline after each OUTRC call), in the order it
 * tests the bits of object word 044B: 0, 1, 3, 4, 5, 2, 8. */
static const struct
{
    uint32_t bit;
    const char *text;
} fs_types[] = {
    {FILETYPE_TERMINAL, "(TERMINAL)"},        {FILETYPE_PERIPHERAL, "(PERIPHERAL)"},
    {FILETYPE_INDEXED, "(INDEXED FILE)"},     {FILETYPE_CONTIGUOUS, "(CONTIGUOUS FILE)"},
    {FILETYPE_ALLOCATED, "(ALLOCATED FILE)"}, {FILETYPE_SPOOLING, "(SPOOLING FILE)"},
    {FILETYPE_TEMPORARY, "(TEMPORARY FILE)"},
};

/* The 11 blanks every line after the FILE line starts with (MUE1 case 10). */
#define FS_INDENT "           "

/* Appends text to out; 0, or -1 when it does not fit. */
static int fs_put(char *out, size_t out_max, size_t *len, const char *text)
{
    const size_t n = strlen(text);
    if (*len + n + 1u > out_max)
        return -1;
    memcpy(out + *len, text, n + 1u);
    *len += n;
    return 0;
}

/* The access letters of one tier in words, "NONE" for none (lane 2: READ; READ, WRITE, APPEND; READ, WRITE,
 * APPEND, COMMON, DIRECTORY; NONE - nd-lang docs/measurements/sintran-commands-2026-12-02.md section 5 and
 * ue-installer-commands-lane2-2026-12-21.md section 5.12). */
static void fs_letters(unsigned tier, char *text, size_t text_max)
{
    static const char *const words[5] = {"READ", "WRITE", "APPEND", "COMMON", "DIRECTORY"};
    size_t len = 0;
    text[0] = '\0';
    for (unsigned i = 0; i < 5u; i++)
    {
        if (!(tier & (1u << i)))
            continue;
        const int w = snprintf(text + len, text_max - len, "%s%s", len ? ", " : "", words[i]);
        if (w < 0 || (size_t)w >= text_max - len)
            return;
        len += (size_t)w;
    }
    if (len == 0)
        snprintf(text, text_max, "NONE");
}

/* A date line "hh.mm.ss  MONTH d, yyyy" (two blanks after the time); 0, or -1 for a month outside 1-12, which
 * was not measured (CREATED 0 printed "?0", sintranx src/docs/analysis-sintran-dates.md section 1). */
static int fs_date(const char *what, uint32_t word, char *line, size_t line_max)
{
    static const char *const months[12] = {"JANUARY",   "FEBRUARY", "MARCH",    "APRIL",
                                           "MAY",       "JUNE",     "JULY",     "AUGUST",
                                           "SEPTEMBER", "OCTOBER",  "NOVEMBER", "DECEMBER"};
    MonNdDate d;
    mon_nd_date_unpack(word, &d);
    if (d.month < 1 || d.month > 12)
        return -1;
    snprintf(line, line_max, FS_INDENT "%s %02d.%02d.%02d  %s %d, %d\r\n", what, d.hour, d.minute,
             d.second, months[d.month - 1], d.day, d.year);
    return 0;
}

int mon_file_statistics_block(const char *user, const char *name_type, char *out, size_t out_max,
                              size_t *out_len, char *why, size_t why_max)
{
    MonFileInfo info;
    MonDirectoryInfo dir;
    char path[1024], owner[64], text[300], line[256], letters[64];
    unsigned word = 0, di = 0, ui = 0, oi = 0;
    uint32_t type = 0;
    size_t len = 0;
    *out_len = 0;
    if (out_max)
        out[0] = '\0';
    int r = mon_file_info(user, name_type, &info, why, why_max);
    if (r)
        return r;
    if (info_host_path(user, name_type, path, sizeof path) != 0)
        return delete_stop(why, why_max, "FILE-STATISTICS: the file's host path not found");
    if (file_type_word(path, &type, text, sizeof text) != 0)
        return delete_stop(why, why_max, text);
    /* bit 0 or 1: DEVICE NUMBER: <word 045B> in place of the size line (FILST 156571B); not measured */
    if (type & (FILETYPE_TERMINAL | FILETYPE_PERIPHERAL))
        return delete_stop(why, why_max,
                           "FILE-STATISTICS of a terminal or peripheral file: not measured");
    if (mon_rights_of_file(path, &word, owner, sizeof owner, text, sizeof text) != 0)
        return delete_stop(why, why_max, text);
    if (!mon_config_get_object_index(user, name_type, &di, &ui, &oi))
        return delete_stop(why, why_max, "FILE-STATISTICS: the file has no object index");
    /* The directory's name, as the host lists it (PACK-ONE on lane 2). Only the main directory: FILST masks the
     * access word for some directories (156371B-156403B, after a routine about the directory; not decoded), and
     * the measured blocks of PACK-ONE printed the word as it is. */
    {
        int found = 0;
        const int n = mon_hf_dir_count();
        for (int i = 0; i < n && !found; i++)
            found = mon_hf_dir_entry(i, &dir) == 0 && dir.index >= 0 && (unsigned)dir.index == di;
        if (!found || di != 0u)
            return delete_stop(why, why_max,
                               "FILE-STATISTICS of a file on another directory than the main one: "
                               "not measured");
    }
    const MonFileFact *const need[] = {&info.bytes,     &info.pages,        &info.created,
                                       &info.last_read, &info.last_written, &info.times_opened};
    for (size_t i = 0; i < sizeof need / sizeof need[0]; i++)
        if (need[i]->state == MON_FACT_UNKNOWN)
            return delete_stop(why, why_max, need[i]->why);
    if (info.created.state == MON_FACT_NEVER)
        return delete_stop(why, why_max,
                           "FILE-STATISTICS of a file with CREATED 0: not measured here");
    /* FILE n : (DIRECTORY:USER)NAME:TYPE;v - the object index in decimal, at the left */
    snprintf(line, sizeof line, "FILE %u : (%s:%s)%s;%u\r\n", oi, dir.name, user, name_type,
             info.version);
    if (fs_put(out, out_max, &len, line))
        goto full;
    /* the type line is always there: the 11 blanks, then the texts with no blank between (5.12 cases 1 and 6) */
    if (fs_put(out, out_max, &len, FS_INDENT))
        goto full;
    for (size_t i = 0; i < sizeof fs_types / sizeof fs_types[0]; i++)
        if ((type & fs_types[i].bit) && fs_put(out, out_max, &len, fs_types[i].text))
            goto full;
    if (fs_put(out, out_max, &len, "\r\n"))
        goto full;
    /* PUBLIC / FRIEND / OWN from bits 14-10, 9-5, 4-0 of object word 043B */
    static const char *const tiers[3] = {"PUBLIC", "FRIEND", "OWN"};
    for (unsigned t = 0; t < 3u; t++)
    {
        fs_letters((word >> (10u - 5u * t)) & 0x1Fu, letters, sizeof letters);
        snprintf(line, sizeof line, FS_INDENT "%s ACCESS : %s\r\n", tiers[t], letters);
        if (fs_put(out, out_max, &len, line))
            goto full;
    }
    /* OPENED n TIME, S unless the count is 1 */
    snprintf(line, sizeof line, FS_INDENT "OPENED %u TIME%s\r\n", (unsigned)info.times_opened.value,
             info.times_opened.value == 1u ? "" : "S");
    if (fs_put(out, out_max, &len, line))
        goto full;
    if (fs_date("CREATED", info.created.value, line, sizeof line) ||
        fs_put(out, out_max, &len, line))
        goto bad_date;
    if (info.last_read.state == MON_FACT_KNOWN &&
        (fs_date("OPENED FOR READ", info.last_read.value, line, sizeof line) ||
         fs_put(out, out_max, &len, line)))
        goto bad_date;
    if (info.last_written.state == MON_FACT_KNOWN &&
        (fs_date("OPENED FOR WRITE", info.last_written.value, line, sizeof line) ||
         fs_put(out, out_max, &len, line)))
        goto bad_date;
    /* n PAGE(S) , m BYTE(S) IN FILE */
    snprintf(line, sizeof line, FS_INDENT "%u PAGE%s , %u BYTE%s IN FILE\r\n",
             (unsigned)info.pages.value, info.pages.value == 1u ? "" : "S",
             (unsigned)info.bytes.value, info.bytes.value == 1u ? "" : "S");
    if (fs_put(out, out_max, &len, line))
        goto full;
    *out_len = len;
    return 0;
bad_date:
    return delete_stop(why, why_max,
                       "FILE-STATISTICS: a date with a month outside 1-12 (not measured)");
full:
    return delete_stop(why, why_max, "FILE-STATISTICS: the block does not fit");
}
