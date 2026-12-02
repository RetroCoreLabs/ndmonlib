# Text parity: ndparity and SHELL-PARITY

SINTRAN III stores text with **even parity in bit 7**: each byte holds an even number of
ones, so a character with an odd number of ones in its low 7 bits has bit 7 set (`C` 0x43 is
stored as 0xC3, CR 0x0D as 0x8D; `A` 0x41 and LF 0x0A stay as they are). Text written on a PC
has bit 7 clear.

No file is converted by guessing from its type, because a SYMB file can hold text and binary
bytes together. A file is kept one of two ways:

- **flagged** (the usual way since 2026-12-01): the file on the PC is plain text, and its side
  file `NAME.TYPE.xat` says `"ndfs.parity": true`. The monitor calls add the parity when a
  program reads it and strip it when a program writes it (see "The parity flag" below);
- **raw**: the file holds the bytes as SINTRAN has them, parity and all.

You flag, unflag and convert the files you name, with one converter
(`src/support/mon_parity.c`) used two ways:

- **`ndparity`**, a program on the PC, for you, your editors and scripts;
- **`SHELL-PARITY`**, a command of the nd100x and nd500x shells. It is the shell's own
  command, not a SINTRAN command (the name says so).

Both take the same actions and print the same lines.

## The parity flag in NAME.TYPE.xat

The owner's decision of 2026-12-01. The key is RetroIO's (`NdfsPropertyBagKeys.Parity`, RetroIO
commit ca210d9), with the same rules, so a folder served by RetroIO and used by the shells
agrees on every file:

- **The side file** of `<root>/USER/NAME.TYPE` is `<root>/USER/NAME.TYPE.xat`: one JSON
  object, lower-case `.xat`. Every key ndmonlib does not own (`rights`, `acorn.*`, other
  `ndfs.*`) is kept when it changes `ndfs.parity`. A change is written to `NAME.TYPE.xat.tmp`
  and renamed over the side file in one step. A side file left with no keys is deleted.
  `src/support/mon_xat.c` is the one copy of this.
- **Side files are not SINTRAN files.** A name ending in `.xat`, `.xat.bad` or `.xat.tmp` is
  skipped by every directory walk: abbreviated names, LIST-FILES, the shells' listings.
  DELETE-FILE deletes the side file with the file.
- **Reading a flagged file**: every byte gets even parity in bit 7, one byte in, one byte out,
  so positions stay the same. A flagged file with a byte that already has bit 7 set is refused
  at open by name (adding parity would lose that bit).
- **Writing a flagged file**: every byte must have even parity, and is written with bit 7
  clear. A byte with odd parity takes the flag off: the parity is put back into the whole file,
  the key is taken out, and the file is raw from then on. A mixed file is never flagged.
- **A new file written by a program** (one its open made, or one that was empty when opened
  for writing, such as a CREATE-FILE then OPEN) is checked when it is closed. When every byte
  has even parity (as RetroIO's `TextParity.IsEvenThroughout`: an empty file too), bit 7 is
  stripped and the key set. Otherwise it is left raw, with no key. A file that had bytes when
  it was opened keeps what it was. A scratch file is never flagged.
- **COPY-FILE** copies the bytes as the host keeps them and gives the destination the source's
  flag, whatever the destination had before: all of its bytes are replaced (BUGS.md M50).
- Every monitor call that moves file bytes goes through the file layer
  (`mon_file_host_read`, `mon_file_host_write`, `mon_file_read_at`, `mon_file_write_at` and
  the block calls in `src/support/mon_file_table.c`); no handler reads or writes the host file
  itself. 412B FileAsSegment maps the host bytes as they are, so it stops the program by name
  on a flagged file.

To use a PC source in a SINTRAN folder, put it there and flag it:

    ndparity FLAG ~/sintran/TEST/HELLO.SYMB

## Raw files: edit on the PC, copy in, copy out

Edit the source anywhere on the PC, outside the SINTRAN folders. Copy it into a SINTRAN user
folder with the parity added in the same step:

    ndparity --root ~/sintran COPY-IN hello.plnc "(TEST)HELLO:SYMB"

After the compiler has written a listing, copy it back with the parity stripped:

    ndparity --root ~/sintran COPY-OUT "(TEST)HELLO:LIST" hello.lst

The SINTRAN name goes through ndmonlib's own name mapping (`mon_translate_path`, the same
mapping the monitor calls use): `(TEST)HELLO:SYMB` is `<root>/TEST/HELLO.SYMB`. The name is
checked first (`mon_check_sintran_name`), so `.`, `/` and `\` never reach a host path. A name
with no `(USER)` takes the current user (`--user` for ndparity, the logged-in user in a
shell). The user folder must exist already; a copy never makes a new user.

## All actions

| Action | What it does |
|--------|--------------|
| `ADD <file>...` | gives every byte even parity, in place |
| `STRIP <file>...` | clears bit 7 of every byte, in place |
| `CHECK <file>...` | says whether the file is plain, even parity, both, mixed or empty; changes nothing |
| `COPY-IN <pc-file> <(USER)NAME:TYPE>` | copies a PC file into the SINTRAN folder, parity added |
| `COPY-OUT <(USER)NAME:TYPE> <pc-file>` | copies a SINTRAN file out to the PC, parity stripped |
| `FLAG <file>...` | strips bit 7 in place and sets `"ndfs.parity": true` in `NAME.TYPE.xat`; refuses a mixed file |
| `UNFLAG <file>...` | adds the parity back in place and takes the key out; refuses a byte with bit 7 set |

ADD and STRIP refuse a flagged file (UNFLAG it first). COPY-IN takes the key off the file it
writes, since that copy holds the parity in its bytes. CHECK says when a file is flagged.

The action word may be in any case. What CHECK reports:

- **plain** - bit 7 clear in every byte;
- **even parity in every byte** - and at least one byte has bit 7 set;
- **plain and even parity both** - every byte has bit 7 clear and an even number of ones
  (`AAA` is one); ADD and STRIP leave it as it is;
- **mixed** - some byte has bit 7 set and some byte has odd parity: binary data, or text with
  and without parity together. ADD, STRIP, COPY-IN and COPY-OUT refuse a mixed file and
  change nothing.

ADD on a file that already has parity, and STRIP on a plain file, leave it byte for byte as
it was. ADD then STRIP gives the PC text back exactly.

## ndparity

    ndparity [--root DIR] [--user NAME] ADD|STRIP|CHECK|FLAG|UNFLAG <file>...
    ndparity [--root DIR] [--user NAME] COPY-IN <pc-file> <(USER)NAME:TYPE>
    ndparity [--root DIR] [--user NAME] COPY-OUT <(USER)NAME:TYPE> <pc-file>

- `--root DIR` - the SINTRAN root (the folder that holds the user folders); else the
  environment variable `SINTRAN_ROOT`. Only the copies need it.
- `--user NAME` - the user for a SINTRAN name with no `(USER)`.
- ADD, STRIP, CHECK, FLAG and UNFLAG take PC paths.
- Exit code: 0 every file went well, 1 a file did not (cannot read or write, mixed, no such
  user), 2 a usage error.

It is built with ndmonlib's own CMake when ndmonlib is the top-level project
(`NDMONLIB_BUILD_TOOLS`, on by default there), lands in `<build>/bin/ndparity`, and
`cmake --install <build>` puts it in `<prefix>/bin`.

## SHELL-PARITY in the shells

    SHELL-PARITY ADD|STRIP|CHECK|FLAG|UNFLAG <file>...
    SHELL-PARITY COPY-IN <pc-file> <(USER)NAME:TYPE>
    SHELL-PARITY COPY-OUT <(USER)NAME:TYPE> <pc-file>

The shell's SINTRAN root is the one it already uses for the monitor calls.

- **nd500x shell**: ADD, STRIP, CHECK, FLAG and UNFLAG take SINTRAN names, `NAME:TYPE` or
  `(USER)NAME:TYPE`, as the shell's other file commands do.
- **nd100x shell**: ADD, STRIP, CHECK, FLAG and UNFLAG take host file names, as the nd100x shell's other
  commands do.

In both, the copies take one PC path and one SINTRAN name as above.

## Tests

`test/unit/test_parity.c` (ctest `parity`): the byte rule for all 256 values, the round trip,
a converted buffer left unchanged by a second conversion, each kind, ADD, STRIP, COPY-IN and
COPY-OUT on files under a temporary SINTRAN root, refused names and users.
`test/ndparity_cli.cmake` (ctest `ndparity_cli`, `ndparity_usage`) runs the program itself
and compares the files byte for byte, FLAG and UNFLAG too.
`test/unit/test_xat_parity.c` (ctest `xat_parity`): the flag through the file layer - a round
trip, reads and writes at odd positions, a new even file flagged at close, a new mixed file
left raw, a byte of odd parity taking the flag off while the other keys stay, FLAG and UNFLAG,
a flagged file with bit 7 set refused, and side files hidden from abbreviations and listings.
