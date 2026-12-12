# ndmonlib

[![Tests](https://github.com/RetroCoreLabs/ndmonlib/actions/workflows/tests.yml/badge.svg)](https://github.com/RetroCoreLabs/ndmonlib/actions/workflows/tests.yml)
[![MON calls](https://img.shields.io/badge/MON%20calls-242%20registered-blue)](docs/mon-implementation-status.md)
[![C11](https://img.shields.io/badge/std-C11-blue)](CMakeLists.txt)
[![License](https://img.shields.io/badge/license-MIT-blue)](LICENSE)

**ndmonlib is a C library that answers the operating-system calls (MON calls) of Norsk Data's SINTRAN III, so an emulator can run old ND programs without booting SINTRAN III itself.**

[What it does](#what-you-can-use-it-for) · [Quick start](#quick-start) · [Building](#building-from-source) · [About SINTRAN III](#about-sintran-iii-and-mon-calls) · [Documentation site](https://retrocorelabs.github.io/ndmonlib/)

A library, built as a static library (`libmon`) and linked into the programs that use it: the
ND-500 emulator nd500x, the ND-100 emulator nd100x and the SINTRAN III desktop sintranx carry it
as a git submodule.

## Why it exists

An ND program asks the operating system for everything - open a file, read a key, print a line,
the time of day - through numbered MON calls. To run such a program on an emulated CPU, something
has to answer those calls the way SINTRAN III answers them, byte for byte, error code for error
code. ndmonlib is that answer, written once and shared by every emulator, so the ND-100 and the
ND-500 get the same files, the same users and the same mistakes fixed in one place.

## What you can use it for

- **Run ND programs in "shell mode"** in nd100x (`--shell`) and nd500x (`--monitor`): the CPU is
  emulated, the MON calls are answered here, with a host folder as the SINTRAN directory.
- **Look up a call:** the [documentation site](https://retrocorelabs.github.io/ndmonlib/) has one
  page per MON call - the manual text, parameters, examples, and what ndmonlib does.
- **Carry out SINTRAN commands** from a program (MON 70B) or a command line: the command table in
  `src/support/mon_command_line.c` holds 65 commands.
- **Users and files the SINTRAN way:** users and passwords in `USERS.JSON`
  ([docs/users-json.md](docs/users-json.md)), file names, own-directory then `(SYSTEM)` lookup,
  file access and the real SINTRAN error codes.
- **Add or strip text parity** with `ndparity` ([docs/parity.md](docs/parity.md)).

## Status

Version 1.0.0 (the CMake project version; no tagged release yet).

- **242 MON calls registered** in `src/core/mon_registry.c`: 21 validated, 105 in progress, 116
  not implemented (`metadata/mon_status.json`, checked 2026-12-12 with
  `tools/generate_mon_status.py --check`: no mismatches). A call that is not implemented stops the
  program by name; it never returns a made-up answer.
- **Tests:** ctest 52 entries, 52 passed, 3 of them reported as skipped because they need Norsk Data files that are not in the repository (s3cp_cmdtable_check, terminal_types, rt_brf_real); run 2026-12-12 on the Debug build.
- Open defects: [docs/BUGS.md](docs/BUGS.md).

## Prerequisites

| # | Requirement | Needed for | How to check |
|---|---|---|---|
| P1 | Linux or WSL with a C11 compiler (gcc) | building | `gcc --version` |
| P2 | CMake | building | `cmake --version` |
| P3 | git, with submodules | cJSON and libxmsg (`external/`) | `git --version` |
| P4 | python3 | the generators and checks in `tools/` | `python3 --version` |

## Quick start

```bash
git clone --recurse-submodules https://github.com/RetroCoreLabs/ndmonlib.git
cd ndmonlib
cmake -S . -B build
cmake --build build -j8
ctest --test-dir build </dev/null
```

## Building from source

The build above is the whole build. CI (`.github/workflows/tests.yml`) builds it twice on
ubuntu-latest - Debug, and Release with `-Werror` - and runs ctest on each.

```bash
cd build
ctest                         # All tests
ctest -R dispatcher -V        # One test, with its PASS/FAIL lines
```

### Using it in an emulator

1. **Add it as a git submodule:**
   ```bash
   git submodule add https://github.com/RetroCoreLabs/ndmonlib.git external/ndmonlib
   git submodule update --init --recursive external/ndmonlib   # brings external/cJSON and external/libxmsg
   ```

2. **Fill in the callbacks** of a `MonContext` (`include/ndmon/mon_types.h`): `read_word`,
   `write_word`, `set_i1`, `set_k_flag` and the rest, written for your CPU and memory.

3. **Dispatch** when the program makes a MON call (`include/ndmon/mon.h`): call `mon_init()` once,
   then for each call set `ctx.mon_number`, `ctx.arg_count` and `ctx.arg_addresses`, call
   `mon_dispatch(&ctx)`, and check `ctx.halt_requested` and `ctx.break_requested` after it.

See [docs/INTEGRATION.md](docs/INTEGRATION.md) for detailed instructions.

### How a call travels

```
Your emulator (ND-500, ND-100)
    │
    ├─ the program makes a MON call
    │
    ├─ the CPU calls mon_dispatch(&ctx)
    │
    ├─ callbacks: ctx.read_word(), ctx.set_i1(), ...
    │         (written for your architecture)
    │
    └─ the handler works only through the callbacks (no direct CPU or MMU access)
         result: a file opened, data read, the program ended, ...
```

A call that is not implemented is logged as `=== UNIMPLEMENTED MON CALL ===` with its octal number
and name, and the program stops (`ctx.halt_requested`).

### Calls by group

<!-- BEGIN generated: mon-function-groups -->
242 registered MON calls (from `src/core/mon_registry.c`), grouped by function as in chapter 2 of *SINTRAN III Monitor Calls* (ND-860228.2 EN):

| Group | Manual section | Example | Count |
|-------|----------------|---------|-------|
| File Operations | 2.4 | 1B INBT | 48 |
| Input and Output Monitor Calls | 2.5 | 3B ECHOM | 29 |
| Monitor Calls for Terminal Handling | 2.6 | 16B MGTTY | 14 |
| Monitor Calls for Printer Handling | 2.7 | 234B SPEFI | 1 |
| Monitor Calls for Error Handling | 2.8 | 56B PASET | 9 |
| File System Operations | 2.9 | 41B ROBJE | 21 |
| RT Program Execution | 2.10 | 11B TIME | 28 |
| Device Handling | 2.11 | 31B EXIOX | 14 |
| Segment Administration | 2.12 | 33B ALTON | 23 |
| Data Communication | 2.13 | 200B XMSG | 4 |
| Monitor Calls for Internal Use | 2.14 | 45B GTYPR | 3 |
| Commonly-Used Monitor Calls | 2.3 | 0B LEAVE | 3 |
| Not grouped in manual | - | 15B SETUP | 45 |
| **Total** | - | - | **242** |

The manual lists some calls in more than one section. Here each call is counted once, in the first section it appears in (section 2.3 Commonly-Used Monitor Calls is checked last), so the rows add up to the total. Example = lowest MON number in the group. Generated by `tools/generate_mon_status.py` - do not edit by hand.
<!-- END generated: mon-function-groups -->

See [docs/mon-implementation-status.md](docs/mon-implementation-status.md) for the complete
per-call listing (auto-generated; machine-readable copy in
[metadata/mon_status.json](metadata/mon_status.json)).

### Implementing a missing call

```bash
# 1. The program stops at an unimplemented MON call; the log names it.

# 2. Look up the MON call
grep '`412B`' docs/mon-implementation-status.md
# Shows: name, status, handler file size, handler symbol

# 3. Implement it
# See: docs/CARVING.md (step-by-step guide)

# 4. Add tests and update metadata
python3 tools/generate_mon_status.py  # Regenerate status docs and README tables
```

### Tools

#### Generate MON status

```bash
python3 tools/generate_mon_status.py
# Reads:  src/core/mon_registry.c + src/handlers/*.c
#         + metadata/mon_function_groups.json
# Writes: metadata/mon_status.json, docs/mon-implementation-status.md,
#         and the function-group table in README.md

python3 tools/generate_mon_status.py --check
# Exit 1 if a handler's registered status disagrees with its source

NDINSIGHT_DIR=<NDInsight repo root> python3 tools/generate_mon_status.py --extract-groups
# Re-read the function groups from the SINTRAN III Monitor Calls manual
# (Developer/MON/Monitor Calls.md in the NDInsight repo)
```

#### MON call YAML: two copies

The call files in `metadata/calls/` are a copy of NDInsight `Developer/MON/calls/` (the master).
Edit both copies in the same round, and never run the import over uncommitted YAML in either repo:
the import writes NDInsight's text over this repo's, so a fact added here only is lost.

```bash
NDINSIGHT_DIR=<NDInsight repo root> python3 tools/import_mon_calls.py --check
# Exit 1 naming every file that differs; write nothing. CI runs this
# (.github/workflows/yaml-copies.yml) against NDInsight main.

NDINSIGHT_DIR=<NDInsight repo root> python3 tools/import_mon_calls.py [--dry-run]
# Copy NDInsight over metadata/calls, absolute paths rewritten to labels
```

#### ndparity

```bash
build/bin/ndparity check hello.plnc
build/bin/ndparity --root ~/sintran copy-in hello.plnc "(TEST)HELLO:SYMB"
build/bin/ndparity --root ~/sintran copy-out "(TEST)HELLO:LIST" hello.lst
# Adds or strips SINTRAN's even parity in bit 7; the same code is the SHELL-PARITY
# command of the nd100x and nd500x shells. See docs/parity.md
```

## Current limitations

- **Most calls are not finished:** 116 of 242 are not implemented and 105 are in progress (see Status).
- **Linux only in CI.** The file layer has Windows code paths (`src/support/mon_file_table.c`);
  no other platform is built by CI.

## About SINTRAN III and MON calls

SINTRAN III was the operating system of Norsk Data's computers, from the NORD-10 in the 1970s
through the ND-100 and the ND-500/ND-5000 family. Programs ask it for services with MON calls:
numbered system calls (written in octal, such as 50B to open a file), described in the manual
*SINTRAN III Monitor Calls* (ND-860228.2 EN). The ND-100 makes them with the `MON` instruction,
the ND-500 with a call into segment 31.

## Documentation

| Document | Purpose |
|----------|---------|
| [Documentation site](https://retrocorelabs.github.io/ndmonlib/) | One page per MON call (manual text, parameters, examples, ndmonlib status and handler notes), rebuilt on every push to `main` |
| [docs/CARVING.md](docs/CARVING.md) | How to identify and implement missing MON calls |
| [docs/INTEGRATION.md](docs/INTEGRATION.md) | Step-by-step integration guide |
| [docs/BUGS.md](docs/BUGS.md) | Defects by number |
| [docs/users-json.md](docs/users-json.md) | The user file `USERS.JSON` |
| [docs/dump-files.md](docs/dump-files.md) | The dump of an ended program: when it is made, how to read it (any editor, nddump, SHELL-DUMP), the form of the file |
| [docs/parity.md](docs/parity.md) | Text parity: the ndparity program and the SHELL-PARITY shell command (add, strip, check, copy in and out of a SINTRAN folder) |
| [docs/mon-implementation-status.md](docs/mon-implementation-status.md) | Auto-generated: implemented-vs-stub audit (validated/in-progress/stub counts, mismatches) |

## Contributing

Bugs go in [docs/BUGS.md](docs/BUGS.md) by number. A change to a call comes with a test that
fails first, and the call's YAML is changed in both copies (see "MON call YAML: two copies").

## Acknowledgements

- cJSON by Dave Gamble (`external/cJSON`), for `USERS.JSON` and the other JSON files.

## License

MIT License — See [LICENSE](LICENSE) for details.
