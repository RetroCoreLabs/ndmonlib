# Plan: one host-services table, and SINTRAN directories from the host

Next: step 3 (nd100x, nd500x, sintranx set the table at start). Outstanding work only. Built: the table
(`include/ndmon/mon_host_services.h`, test `host_services`) with entries rt, slicer, fa_client and
directories; `mon_host_services_set` hands rt and slicer to the old setters, and
`mon_fa_client_set_host_from_services` hands the fa_client entry on. The old setters stay as they are.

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

What it must answer (SINTRAN rules: sintranx `src/docs/plan-directories.md` section 1):

```c
typedef struct MonDirectoryInfo {
    char     name[17];     /* as SINTRAN prints it (alias or the disc's own) */
    uint16_t index;        /* directory index */
    bool     main, is_default, read_only;
} MonDirectoryInfo;

typedef struct MonDirectoryHost {
    void *ctx;
    /* The entered directories, by index order. */
    size_t (*count)(void *ctx);
    int    (*entry)(void *ctx, size_t i, MonDirectoryInfo *out);
    /* A directory name as typed (whole or short) to its index: 0, or the SINTRAN error
     * 026B DIRECTORY NOT ENTERED / 027B AMBIGUOUS DIRECTORY NAME. */
    int    (*find)(void *ctx, const char *name, uint16_t *index);
    /* Where the files of user on directory index live, for the file layer. */
    int    (*user_folder)(void *ctx, uint16_t index, const char *user, char *path, size_t max);
} MonDirectoryHost;
```

- Shell mode (no host entry): one directory, PACK-ONE, index 0, main and default, the SINTRAN root as today;
  `mon_translate_path_lookup` keeps its own-directory-then-SYSTEM order.
- sintranx: answers from its directory mounts; under each mount the users are the only first level.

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

1. The table type, `mon_host_services_set`, a test that sets and reads every entry. Nothing moves.
2. Each of the five hooks reads its entry; its `*_set_host` writes the entry. Existing tests unchanged.
3. nd100x, nd500x, sintranx: one `mon_host_services_set` at start in place of the separate calls; pins moved.
4. The directory entry, shell-mode implementation, a test with a fake host of two directories (find by whole
   and short name, 026B, 027B, user folder); `mon_translate_path*` ask it. API reported to sintranx (PLAN I1).
