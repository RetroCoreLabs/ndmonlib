# Text parity: ndparity and SHELL-PARITY

SINTRAN III stores text with **even parity in bit 7**: each byte holds an even number of
ones, so a character with an odd number of ones in its low 7 bits has bit 7 set (`C` 0x43 is
stored as 0xC3, CR 0x0D as 0x8D; `A` 0x41 and LF 0x0A stay as they are). Text written on a PC
has bit 7 clear.

Nothing converts files on its own, because a SYMB file can hold text and binary bytes
together. You convert the files you name, with one converter (`src/support/mon_parity.c`)
used two ways:

- **`ndparity`**, a program on the PC, for you, your editors and scripts;
- **`SHELL-PARITY`**, a command of the nd100x and nd500x shells. It is the shell's own
  command, not a SINTRAN command (the name says so).

Both take the same actions and print the same lines.

## The usual way: edit on the PC, copy in, copy out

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

    ndparity [--root DIR] [--user NAME] ADD|STRIP|CHECK <file>...
    ndparity [--root DIR] [--user NAME] COPY-IN <pc-file> <(USER)NAME:TYPE>
    ndparity [--root DIR] [--user NAME] COPY-OUT <(USER)NAME:TYPE> <pc-file>

- `--root DIR` - the SINTRAN root (the folder that holds the user folders); else the
  environment variable `SINTRAN_ROOT`. Only the copies need it.
- `--user NAME` - the user for a SINTRAN name with no `(USER)`.
- ADD, STRIP and CHECK take PC paths.
- Exit code: 0 every file went well, 1 a file did not (cannot read or write, mixed, no such
  user), 2 a usage error.

It is built with ndmonlib's own CMake when ndmonlib is the top-level project
(`NDMONLIB_BUILD_TOOLS`, on by default there), lands in `<build>/bin/ndparity`, and
`cmake --install <build>` puts it in `<prefix>/bin`.

## SHELL-PARITY in the shells

    SHELL-PARITY ADD|STRIP|CHECK <file>...
    SHELL-PARITY COPY-IN <pc-file> <(USER)NAME:TYPE>
    SHELL-PARITY COPY-OUT <(USER)NAME:TYPE> <pc-file>

The shell's SINTRAN root is the one it already uses for the monitor calls.

- **nd500x shell**: ADD, STRIP and CHECK take SINTRAN names, `NAME:TYPE` or
  `(USER)NAME:TYPE`, as the shell's other file commands do.
- **nd100x shell**: ADD, STRIP and CHECK take host file names, as the nd100x shell's other
  commands do.

In both, the copies take one PC path and one SINTRAN name as above.

## Tests

`test/unit/test_parity.c` (ctest `parity`): the byte rule for all 256 values, the round trip,
a converted buffer left unchanged by a second conversion, each kind, ADD, STRIP, COPY-IN and
COPY-OUT on files under a temporary SINTRAN root, refused names and users.
`test/ndparity_cli.cmake` (ctest `ndparity_cli`, `ndparity_usage`) runs the program itself
and compares the files byte for byte.
