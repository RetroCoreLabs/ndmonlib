# Dump files

When a program is ended by a fault, the emulators (nd500x, nd100x) write what is known about it into
a file. The owner of the program can read it with any editor; `nddump` and the shells' `SHELL-DUMP`
read it too. The code is `src/support/mon_dump.c`, the interface `include/ndmon/mon_dump.h`.

## When, where and how many

- A dump is made for: a trap the program does not handle, an illegal or privileged instruction,
  faults without end, an ND-100 fault, a monitor call stopped by name, the instruction limit.
- None for: ESCAPE, a normal end, a file error the program ends itself with (65B, 400B), another
  program started in its place (70B, 317B), ended input, a program that could not be loaded, a
  debugger's stop, a logout or a closed window.
- The file is `NAME-001.DUMP` in the user's dump folder `<root>-DUMPS/<USER>/`, beside the SINTRAN
  root and outside every user's area (owner's decision, 2026-12-11; SINTRAN III itself writes no
  dump). The name: the first 10 characters of the program's name and a number that goes up to 999.
  It is no SINTRAN file: no side file, no object index, no entry in any SINTRAN directory, not seen by
  LIST-FILES or any monitor call. Dumps written before 2026-12-11 into the user's own folder stay
  there as ordinary files of the user; they are neither moved nor deleted.
- Only the user of the emulator's process may read it: host file mode 0600 and folders 0700 from the
  moment they are made (on Windows: an access list with that user alone, nothing taken over from the
  folder above). It holds the program's memory, so whatever text and file contents the program had
  there. It is never sent anywhere.
- At most 32 MB. What does not fit is left out and the report says so.
- The last 10 complete dumps of a user are kept; the oldest is deleted when a new one is complete.
  Only files of ours are deleted: the name form above and the first line `NDDUMP 1`. Copy a dump on the host to
  another name to keep it.
- No dump for a user that is not in `USERS.JSON` of the SINTRAN root; the run's result says so.
- Dumps are not charged to the user's page quota (`users-json.md`): they are outside SINTRAN.
- It is written in pieces of 256 KB, so another user's monitor calls come in between. A dump that was
  cut off (the host ended, a full disk) has no END block: the reader says it is cut off, it does not
  count as one of the 10, and the user's next complete dump deletes it once nobody has written to it
  for ten minutes.
- A dump that cannot be written never changes how the program ended.

## Reading one

In any editor: the text comes first, about two pages, lines ended CR LF. Addresses and numbers are
octal with B. After it come binary blocks; an editor shows them as rubbish. Do not save the file.

| Part of the text | Holds |
|---|---|
| the first lines | program, parameters, user, terminal, host time of start and end |
| Why it ended | the words on the screen |
| Where, The instruction | segment and octal address; the failing instruction |
| Registers | those of the CPU at the stop |
| Call chain | the newest call first |
| The last monitor calls | 16 of the 64 kept, each with its argument addresses (ND-500; `=` and the value where it was read) or registers (ND-100) and how it went |
| Open files | number, name, access, position, length |
| The last lines on the terminal | 24 lines; a control character as `<33>` |
| Not taken | what could not be taken, and why |
| In the blocks | their names and lengths |

Programs:

    nddump FILE                          the text
    nddump -l FILE                       the blocks, each good or damaged
    nddump -b REGS FILE                  one block
    nddump -m D 1000200000B 40B FILE     memory: space letter, byte address, count
    nddump -d FILE1 FILE2                the blocks that differ

    SHELL-DUMPS                          in the nd500x and nd100x shells: the dumps of the user
    SHELL-DUMP LED-NEW-001               the text of one

## The form

    NDDUMP 1 500 0000002114     CR LF     kind (100, 500 or snx), offset of the FF byte, 10 digits
    the text                    lines ended CR LF, ASCII
    FF 00
    block, block, ..., END

A block, high byte first: name (4 letters), version (2 bytes), flags (2), length (4), CRC-32 of the data
(4, the one of zip), the data. Flags: 1 could not be made (the data is the reason), 2 cut. A reader
skips a block it does not know. The version in the first line goes up only when an old reader would
read wrongly. Memory is counted in bytes on both machines.

| Block | Form | Holds |
|---|---|---|
| PROG, STOP, SESS, VERS, REGS | JSON object | program and user; the stop; the session; the versions; registers |
| CALL, MONC, FILE, LAST | JSON array | frames; the last 64 monitor calls, oldest first; open files; the last instruction addresses, oldest first |
| CONS | bytes | the last 4,096 bytes written to the terminal |
| MAP | binary | the CPU's tables (the emulator's documents say the form) |
| MEM | binary | page size (4 bytes), then pages: space letter, flags, 2 zero bytes, virtual page (4), physical page (4), the data. Flags 1: all zeros, no data. 2: no data, the physical page stands elsewhere in the block |
| END | empty | the dump is complete |

The monitor call ring is written around every call from what the dispatch has in its hands: it reads no
memory of the program and keeps no text. The value of an ND-500 argument is kept only where the generated
fetch has read it for the call.
