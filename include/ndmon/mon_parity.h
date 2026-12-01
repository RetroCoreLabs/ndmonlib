/*
 * mon_parity.h - even parity in bit 7 of text bytes: add it, strip it, check a file, and copy
 * a file between the PC and a SINTRAN user folder with the parity added or stripped on the way.
 *
 * SINTRAN III stores text with even parity in bit 7 (the 8 bits of each byte hold an even
 * number of ones). Text written on a PC has bit 7 clear. Nothing converts files on its own,
 * because a SYMB file can hold text and binary bytes together; the user converts the files he
 * names, with this code. It is the one copy: the ndparity program (tools/ndparity) and the
 * SHELL-PARITY command of the nd100x and nd500x shells all call it.
 *
 * Kinds of file (mon_parity_check_buf):
 *   PLAIN  - bit 7 clear in every byte, and at least one byte has an odd number of ones in its
 *            low 7 bits (so adding parity changes it);
 *   EVEN   - every byte has even parity, and at least one has bit 7 set;
 *   BOTH   - bit 7 clear AND even parity in every byte (for example "AAA"); adding and
 *            stripping both leave it as it is;
 *   MIXED  - some byte has bit 7 set and some byte has odd parity: binary data, or text with
 *            and without parity together. Add, strip, copy-in and copy-out refuse such a file
 *            and change nothing;
 *   EMPTY  - no bytes.
 *
 * FLAG and UNFLAG (owner's decision 2026-12-01): a file on the PC stays plain text, and its side
 * file NAME.TYPE.xat says "ndfs.parity": true when SINTRAN keeps it with even parity (the key of
 * RetroIO NdfsPropertyBagKeys.Parity, mon_xat.h). The file layer (mon_file_table.c) adds the
 * parity when a program reads such a file and strips it when a program writes one.
 *   FLAG   - any kind but MIXED: bit 7 cleared, the key set;
 *   UNFLAG - a flagged file with bit 7 clear in every byte: parity added, the key taken out.
 * ADD and STRIP refuse a flagged file; COPY-IN takes the key off the file it writes.
 */
#ifndef NDMON_MON_PARITY_H
#define NDMON_MON_PARITY_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MON_PARITY_ADD,      /* add even parity in place */
    MON_PARITY_STRIP,    /* clear bit 7 in place */
    MON_PARITY_CHECK,    /* report the kind, change nothing */
    MON_PARITY_COPY_IN,  /* PC file -> SINTRAN user folder, parity added */
    MON_PARITY_COPY_OUT, /* SINTRAN user folder -> PC file, parity stripped */
    MON_PARITY_FLAG,     /* strip in place and set ndfs.parity in NAME.TYPE.xat (mon_xat.h) */
    MON_PARITY_UNFLAG    /* add in place and take ndfs.parity out of NAME.TYPE.xat */
} MonParityAction;

typedef enum {
    MON_PARITY_EMPTY,
    MON_PARITY_PLAIN,
    MON_PARITY_EVEN,
    MON_PARITY_BOTH,
    MON_PARITY_MIXED
} MonParityKind;

/* What mon_parity_check_buf counted. */
typedef struct {
    size_t bytes;    /* bytes in the buffer */
    size_t bit7_set; /* bytes with bit 7 set */
    size_t odd;      /* bytes whose 8 bits hold an odd number of ones */
} MonParityCount;

/* The byte with bit 7 set or cleared so its 8 bits hold an even number of ones. */
uint8_t mon_parity_even_byte(uint8_t b);

/* Every byte given even parity; returns the number of bytes that changed. */
size_t mon_parity_add_buf(uint8_t *buf, size_t n);

/* Bit 7 cleared in every byte; returns the number of bytes that changed. */
size_t mon_parity_strip_buf(uint8_t *buf, size_t n);

/* The kind of the bytes; *count filled when not NULL. */
MonParityKind mon_parity_check_buf(const uint8_t *buf, size_t n, MonParityCount *count);

/* The flag of a host file taken off: parity added to every byte, "ndfs.parity" taken out of its
 * side file. Refused when a byte has bit 7 set already (a flagged file is 7-bit text). The file
 * layer calls it when a program writes a byte with odd parity to a flagged file, UNFLAG on the
 * named files. Returns 0, or -1 with why set. */
int mon_parity_unflag_path(const char *path, char *why, size_t why_max);

/* A new file written by a program, at its close (mon_file_table.c): when every byte has even
 * parity (an empty file too, as RetroIO TextParity.IsEvenThroughout), bit 7 is stripped and
 * "ndfs.parity" set. Returns 1 when flagged, 0 when not (a byte has odd parity: left as it is),
 * -1 with why set when the file could not be read or written. */
int mon_parity_flag_if_even(const char *path, char *why, size_t why_max);

/* A short text for a kind, e.g. "plain" or "even parity". */
const char *mon_parity_kind_text(MonParityKind kind);

/* "add", "strip", "check", "copy-in", "copy-out", "flag", "unflag" (any case) -> 0 and
 * *action; else -1. */
int mon_parity_action_from_word(const char *word, MonParityAction *action);

/* The host path of a SINTRAN file name (USER)NAME:TYPE under the SINTRAN root
 * (mon_config_get_sintran_root), built by mon_translate_path from a name that passed
 * mon_check_sintran_name; with no (USER), the current user (mon_config_get_current_user).
 * The user folder must exist; a file name is never made into a new user.
 * Returns 0, or -1 with why set. */
int mon_parity_sintran_host_path(const char *sintran_name, char *host_path, size_t n, char *why,
                                 size_t why_max);

/* ADD, STRIP or CHECK on one host file, one line written to out (shown is the name printed;
 * NULL prints path). Returns 0, or 1 when the file could not be read or written, or was
 * MIXED for ADD or STRIP. */
int mon_parity_file(FILE *out, MonParityAction action, const char *path, const char *shown);

/* COPY_IN (from = PC path, to = SINTRAN name) or COPY_OUT (from = SINTRAN name, to = PC
 * path), one line written to out. Returns 0, or 1 on an error or a MIXED source. */
int mon_parity_copy(FILE *out, MonParityAction action, const char *from, const char *to);

/* The whole command for a shell or the ndparity program: argv[0] is the action word, the
 * rest are files, or the two names of a copy (copy-in <pc-file> <sintran-name>, copy-out
 * <sintran-name> <pc-file>). For add, strip and check the files are SINTRAN names under the
 * SINTRAN root when sintran_names is not 0 (the nd500x shell), else host paths (the ndparity
 * program, the nd100x shell). Prints the usage text for a bad action. Returns 0 when every
 * file went well, 1 when one did not, 2 for a usage error. cmd is the name the usage shows. */
int mon_parity_command(FILE *out, const char *cmd, int argc, char **argv, int sintran_names);

/* The usage text, cmd as the command name. */
void mon_parity_usage(FILE *out, const char *cmd);

#ifdef __cplusplus
}
#endif

#endif /* NDMON_MON_PARITY_H */
