/*
 * mon_terminal_types.h - terminal types: the list from the system's VTM file, the startup
 * default, and the SET-TERMINAL-TYPE / GET-TERMINAL-TYPE commands of a front end's shell.
 *
 * Shared by every front end that runs programs without SINTRAN (nd500x --monitor, nd100x
 * --shell), so both read the same VTM file the same way and store the type where MON 16B
 * GetTerminalType and 17B SetTerminalType read and write it (mon_terminal_state.h).
 *
 * The type numbers and names are NOT written in this code: SINTRAN III takes them from the
 * terminal-definition (VTM) file the system has, e.g. DDBTABLES-G06:VTM, which carries the
 * "<number>: <name>" list it prints. Different VTM files carry different lists, so the list
 * is read from whatever VTM file is under the SINTRAN root.
 */
#ifndef NDMON_MON_TERMINAL_TYPES_H
#define NDMON_MON_TERMINAL_TYPES_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MON_VTM_MAX      256 /* entries kept from one VTM file */
#define MON_VTM_NAME_MAX 40  /* bytes of a name, with the closing 0 */

/* The terminal types of one VTM file. */
typedef struct {
    int count;                               /* entries in num[] / name[] */
    int num[MON_VTM_MAX];                    /* the type number */
    char name[MON_VTM_MAX][MON_VTM_NAME_MAX]; /* its name, as the file has it */
    char path[1024];                         /* the file read; "" when none */
} MonVtmList;

/* Reads the "<number>: <name>" entries out of the bytes of a VTM file into *out (path left
 * as it is). An entry is 1 to 3 digits at the start of a field (after a space or a control
 * byte, or at byte 0), ':', spaces, then a name that starts with a letter and ends at two
 * spaces or a control byte. Returns the number of entries. */
int mon_vtm_parse(const unsigned char *buf, size_t n, MonVtmList *out);

/* Reads the file at path (at most 8 MB) with mon_vtm_parse. Returns the number of entries,
 * or -1 when the file cannot be read; out->path is set to path on success. */
int mon_vtm_load_file(const char *path, MonVtmList *out);

/* Finds a *.VTM file under the SINTRAN root (mon_config_get_sintran_root, "." when empty):
 * in the current user's folder first, then in SYSTEM. Returns 1 and fills out, else 0. */
int mon_vtm_locate(char *out, size_t n);

/* The list of the VTM file mon_vtm_locate finds, read once and kept until
 * mon_vtm_invalidate (call it when the user or the root changes). count is 0 when there is
 * no VTM file. */
const MonVtmList *mon_vtm_current(void);
void mon_vtm_invalidate(void);

/* The name of a type in mon_vtm_current(); NULL when the type is not listed. */
const char *mon_vtm_name(int type);

/* Prints the list of mon_vtm_current() to out, two per row, or says no VTM file was found. */
void mon_vtm_print_list(FILE *out);

/* The type a terminal has before anything sets it, which MON 16B gives on its first read:
 * the environment variable NDMON_TERMINAL_TYPE, else ND500X_TERMINAL_TYPE (nd500x's older name,
 * still read), else 0, "not set", as SINTRAN III gives (BUGS M24). A front end that knows the
 * terminal sets the type itself with mon_set_terminal_type (mon_terminal_state.h). */
int32_t mon_terminal_type_default(void);

/* The shell command SET-TERMINAL-TYPE [<terminal>],<type>: the last argument is the type
 * (so "53" and ",,53" both work; the manual's example is ",,53"); with no type, or one that
 * is not a number, the list from the VTM file is printed. The type is stored for device
 * with mon_set_terminal_type, where 16B and 17B read and write it. argv[0] is the command. */
void mon_shell_set_terminal_type(FILE *out, int argc, char **argv, uint32_t device);

/* The shell command GET-TERMINAL-TYPE: prints the type stored for device, with its name
 * from the VTM file when listed. */
void mon_shell_get_terminal_type(FILE *out, uint32_t device);

#ifdef __cplusplus
}
#endif

#endif /* NDMON_MON_TERMINAL_TYPES_H */
