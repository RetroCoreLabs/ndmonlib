# Plan: one host-services table, and SINTRAN directories from the host

Next: step 3 (bytes of open files through the host). Outstanding work only. Built so far:

- the table, `include/ndmon/mon_host_services.h` (test `host_services`): entries session (the default hooks of
  a session that set none of its own), rt, slicer, fa_client, directories. `mon_host_services_set` hands rt
  and slicer to the old setters; `mon_fa_client_set_host_from_services` hands fa_client on. The old setters
  stay and work.
- the directories entry, `include/ndmon/mon_host_files.h` (test `host_files`, a fake host for a root that is
  not on the disc): what is done to a PATH. `mon_path.c` and the path work of `mon_file_table.c` and
  `mon_xat.c` go through it; with no entry the built-in answers from host folders as before.

Owner's order (2026-12-12, passed on by the coordinating session): one host-services table in ndmonlib; the
five host hooks of today become its entries; the callers in nd100x, nd500x and sintranx move through it in the
same chain; then an entry for SINTRAN directories, which sintranx answers from its file system and the
nd100x/nd500x shell mode answers with today's lookup. The direction behind it: sintranx owns sockets, threads
and the file system; ndmonlib talks to the sintranx kernel only through this one table (nd-lang memory
"sintranx OS direction 2026-12-11").

## 1. The hooks of today (read in the code at ndmonlib fdf018d)

| Hook | Where | Scope | What the host does |
|---|---|---|---|
| `MonRtHost` | `include/ndmon/mon_rt.h`, `mon_rt_set_host` | process | start, abort, restart (woken) an RT program |
| `MonSessionHooks` | `include/ndmon/mon_session.h`, `mon_session_set_hooks` | **one session** | run a command, a program, a :DOM; terminal output from another session |
| `MonXmsgNetOps` | `include/ndmon/mon_xmsg.h`, `mon_xmsg_set_net` | **one XMSG kernel** | send a message on a link, start a link, reachable, unacknowledged |
| `MonSlicerHostFn` | `include/ndmon/mon_slicer.h`, `mon_slicer_set_host` | process | what each terminal's program does now |
| `MonFaClientHost` | `src/cosmos/mon_fa_client.h`, `mon_fa_client_set_host` | process | reach a system's link node, the time, wake a terminal, link alive |

Two of them are not process-wide: session hooks differ per session, net ops per kernel (two kernels in one
process since da69e4c). So the table cannot simply replace them with one global copy each. Read in the code (2026-12-12): the
net ops are not the host's at all - `mon_xmsg_net` attaches its own ops to the kernel it serves
(`src/net/mon_xmsg_net.c`, `mon_xmsg_set_net(k, &ops)`), so they are not an entry. Session hooks stay per
session; the table's `session` entry is the default for a session that set none of its own
(`mon_session_hooks_of`, read by 70B, 317B, the program start of mon_command.c and output to another
terminal).

## 2. Design

```c
typedef struct MonHostServices {
    void *ctx;                          /* the host's own pointer, passed to every entry */
    const MonRtHost        *rt;         /* NULL: RT programs stop by name, as today */
    const MonSessionHooks  *session;    /* the default for a session that sets none of its own */
    const MonXmsgNetOps    *xmsg_net;   /* given to the system's kernel at START-XMSG */
    MonSlicerHostFn         slicer;
    const MonFaClientHost  *fa_client;
    const MonDirectoryHost *directories;   /* section 3; NULL: the built-in lookup (shell mode) */
} MonHostServices;

void mon_host_services_set(const MonHostServices *h);   /* copied; NULL takes every entry away */
const MonHostServices *mon_host_services(void);
```

- Per-session and per-kernel tables stay where they are; the table's entry is the default each one starts
  from. `mon_session_set_hooks` and `mon_xmsg_set_net` keep working for a host that needs more than one.
- The five `*_set_host` calls stay for one release as thin wrappers that change one entry, so nd100x, nd500x
  and sintranx move one by one, each commit building. They are removed only when Ronny says so (rule: no
  removal without being told).

## 3. The directory entry

### 3.1 Built: what is done to a path (`mon_host_files.h`)

A path is the one `mon_translate_path` makes (the SINTRAN root, the user, `NAME.TYPE`). The host decides what
it is. This is the API sintranx fills in (sintranx PLAN I1):

```c
typedef struct MonHostStat {
    bool exists, is_dir, is_plain;   /* is_plain: not a folder, device, FIFO or socket */
    uint64_t size;
    int64_t mtime, atime, ctime;      /* seconds since 1970 UTC; ctime is used as the SINTRAN created date */
} MonHostStat;
typedef int (*MonHostListFn)(void *user, const char *name);       /* nonzero: stop */
typedef struct MonDirectoryHost {
    void *ctx;
    int (*stat)(void *ctx, const char *path, MonHostStat *out);      /* 0 (exists may be false), -1 */
    int (*list)(void *ctx, const char *dir, MonHostListFn fn, void *user); /* 0, 1 no folder, -1 */
    int (*make_dir)(void *ctx, const char *path);    /* 0 made or already a folder */
    int (*remove_dir)(void *ctx, const char *path);  /* 0 removed or not there */
    int (*remove)(void *ctx, const char *path);      /* 0 removed */
    int (*rename)(void *ctx, const char *from, const char *to);
} MonDirectoryHost;
/* set: MonHostServices.directories = &ops; mon_host_services_set(&services); */
```

Every function is needed when the entry is set; a NULL one fails (-1) with a log line naming it.
`mon_host_files_builtin()` gives the host-folder answers, for a host that keeps some paths in folders.

Still on the host directly, each to move:

- the bytes of open files: `mon_host_open` gives a `FILE*` that `mon_file_table.c` reads, writes, seeks and
  truncates (about 40 places), and `mon_xat.c` writes its side file through a temp file and a rename;
- the private folder (`host_mkdir_private`, mode 0700), the same-file test by device and inode
  (`mon_file_table.c` near line 127), the delete check that reads nanosecond times (`mon_file_delete`);
- outside the file table: `mon_parity.c`, `mon_dump.c` (one stat each), `mon_command.c` and the 256B/257B
  handlers (one exists test each), `mon_terminal_types.c` (reads its own data folder), `mon_config.c`
  (`USERS.JSON`), `mon_segments.c`.

### 3.2 The list of directories

What SINTRAN asks about directories (sintranx `src/docs/plan-directories.md` section 1): the entered
directories, a name as typed (whole or short) to its index, 026B DIRECTORY NOT ENTERED, 027B AMBIGUOUS
DIRECTORY NAME. Built: the entry's `dir_count` and `dir_entry` (`MonDirectoryInfo`: name, index, main,
default, read-only) and `mon_directory_find`, which is GDIRI (L07 006-S3FS @047402): COMPS on each
directory, an exact match taken at once, 026B when nothing matched, 027B for more than one short match
(test `directories`, a fake host of two directories). Nothing calls it yet; the file layer still uses
the user folder.
Shell mode: one directory, PACK-ONE, index 0, main and default.

**Decided (owner rule 2026-12-11, applied 2026-12-12): ndmonlib always talks to the sintranx kernel, and
the kernel talks to servers.** So to ndmonlib a directory is not a host folder. The directory entry gives
FILE OPERATIONS for a directory - open, read, write, close, list, create, delete, stat, as many as the
file layer (`mon_file_table`, `mon_path`) needs - in place of `user_folder`. The host decides what a
directory is: a host folder, an .IMG image, a remote system. The disc-image library lives on the host
side: the sintranx VFS for sintranx; for nd100x/nd500x shell mode a host implementation that keeps the
local-folder lookup of today (and may later use norskdata-ndfs). No ndfs code inside ndmonlib.

**Open:**

1. Which directories the no-directory lookup walks between the own and SYSTEM's (GFILI 133-143) is not
   measured; until it is, only those two, as today.

## 4. Steps

3. The bytes of open files through the entry: an open-file handle with read, write, seek, size, truncate,
   flush, close in place of `FILE*` in `mon_file_table.c` and the handlers that seek (62B, 74B); the side file
   of `mon_xat.c`. The built-in keeps the `mon_host_open` checks (no device, never waits).
4. The rest of section 3.1's list.
6. nd100x, nd500x, sintranx set the table at start (one `mon_host_services_set`) in place of the separate
   calls; pins moved. The old setters stay until Ronny says otherwise.
