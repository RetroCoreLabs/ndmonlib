# ndmonlib - open defects

Each entry names the call, what SINTRAN III does, what this library does, and what is
not known. The SINTRAN III results come from nd-lang's probes run under SINTRAN III
VSX/500 L on the nd100x emulator with its ND-5000 (both emulators, no real ND hardware),
written up in nd-lang `docs/measurements/moncalls-lane2-2026-11-30.md` and
`docs/measurements/moncalls-lane2-break-2026-11-30.md`.

## M2 - 122B ReserveResource: answered from the measured device lists (2026-11-30); above them open

SINTRAN III on the lane-2 pack, WaitFlag 1, every number from 0 upward, each reserved one
released at once with 123B (nd-lang probes MC28 and MC32,
`docs/measurements/moncalls-m7-122b-214b-2026-11-30.md` section 2 and
`docs/measurements/moncalls-m8-2026-11-30.md`): the input part reserved 549 numbers up to
1794, the output part 141 numbers up to 1789; every other number gave status -1 with no error
return. Right after the last number SINTRAN III stopped both times ("Sintran halt in ERRFATAL",
L-reg 010623). The library now answers from those two lists (`mon_122B_ReserveResource.c`):
a listed number is reserved (status 0), an unlisted one gives -1.

Still open:

- Numbers above 1789 (output part) and 1794 (input part): not known, the call stops by name.
  Which number stops SINTRAN III, and why, was not found. Probes MC37 to MC40 (nd-lang
  `docs/measurements/moncalls-m9-2026-11-30.md` section 4): 1790 and 1791 alone answer -1 and do
  not stop it; a loop over 0 to 2047 stops after 1792 calls with nothing printed as well, so the
  halt follows the number of calls in one program, not one device number or the output. Whether
  it is SINTRAN III's own fault or the nd100x / ND-5000 emulation's was not found.
  Where it stops (read 2026-11-30 in the carved L07 resident, NDInsight
  `tools/sintran-segment-carver/versions/L-VSX-500/resident/SINTRAN-DATA_commoncode.bin`, base 0,
  nd100-dis; symbols SYMBOL-1-LIST / SYMBOL-2-LIST of L07; nd-lang
  `docs/measurements/moncalls-m10-2026-11-30.md` section 3): L 010623 is the return address of
  `JPL I 102` at 010622 inside `BRELE` = BRELEASE (010610), the routine that gives a reserved
  resource back. Before it gives anything back it checks the address in B (the datafield of
  the resource): `LDT I 106` loads the word at RTSTA (004020, pointer at 010722), `LDT 104`
  loads 031041 (the word at 010723; the symbol ERTBS/THISS has that value); when B lies in
  [RTSTA, 031041) - the RT descriptions, not a device datafield - it calls ERRFATAL
  (pointer 010724 -> 000215 = ERRFA). The other two ERRFATAL calls in BRELE return to 010630
  and 010634, so the L-register names this check. So: after about 1792 calls SINTRAN III was
  asked to release something whose address is an RT description. Why the address is wrong
  after that many calls - SINTRAN III's own table handling or a fault of the nd100x / ND-5000
  emulation - is still not known; it needs B and the reservation chain read live at the halt.
  The library cannot reach this: it stops by name above the measured lists.
- MC39 reserved 646 in the output part, MC32 gave -1 for it; the list keeps MC32's answer.
- WaitFlag 0 (wait while busy): not measured. A listed number is reserved as before (NC-A06,
  CAT-CAT5-B06 and CPU-STAT reserve device 1, input part, this way); an unlisted one stops by
  name.
- A -1 does not tell a missing device from one another program holds (the line printer, 5,
  gave -1 in both parts); nothing measured here tells them apart.
- The lists are those of one pack and one machine configuration.

## M3 - 214B GetUserName: no form from PLANC-500 names a user

From a PLANC-500 program through MON-CALL-LIB (`#MON_P`), under SINTRAN III:

- five parameters `(Name(0:31), DirIndex, UserIndex, RemoteFlag, RemoteSystem(0:63))`: the
  error return and nothing written for (0,0), (-1,-1), (0,1) and (1,0) (probe MC24); for (0,0),
  which is SYSTEM's own index by ExecutionInfo 143B, the error code is 176 = 260B "File-access
  reentrant segments not loaded" (probe MC25);
- three parameters `(Name, 0, 0)`: the error return with error code 268435888 (2000000660B);
  the next three-parameter call stopped with a protect violation at logical address 12B in
  MON-CALL-LIB (probe MC25). nd500x shows the same trap, so it is the library, not the monitor;
- one parameter: a protect violation (probe MC22).

This library writes the current user name and reports success. It is NOT changed to the
error: the ND Linker calls 214B and runs under SINTRAN III, so the linker's own call form is
answered there, and the linker runs on this library under nd500x. That form has not been
measured. Open: measure the linker's call (its parameters and the answer), then make the
handler give each form what SINTRAN III gives.

Since 2026-11-30 the call is registered not implemented and refused by name. Traced under
nd500x --monitor (nd-lang `docs/measurements/moncalls-m7-122b-214b-2026-11-30.md` section 3), LINKER-B01 made no 214B call in a full link, in a LOAD of a
library found only under SYSTEM, or in a LOAD of a file that does not exist. The four bytes
F8 00 00 8C (a CALLG target 37B9+214B) appear once in LINKER-B01:DOM, at file offset 2D242
hex; that place was not disassembled. Open: find a linker command that makes the call, then
measure it on SINTRAN III.

## M4 - 21B InUpTo8Bytes: the end of the buffer

Done for the measured cases (probe MC26): up to 8 bytes or through the break character,
through the descriptor, NoOfBytes in the second parameter. Not measured: what SINTRAN III does
when the buffer runs out before 8 bytes and before a break character. Here the call ends with
the bytes it has. A device other than the own terminal is refused by name.

## M5 - 503B InputString keeps its own break rule

313B, 21B and `mon_is_break_char` use SINTRAN's break tables BRK0..BRK6 and, before any
SetBreak, break on every character (measured with 313B, probe MC26). 503B InputString has its
own copy of the rule: MAC characters (CR, LF, ESC, ctrl-D, apostrophe) when no SetBreak was
made, `ch < 32` for strategy 1 (BRK1 leaves LF out and has DEL), and the MAC set for
strategies 2 to 6. How SINTRAN III ends an InputString with no SetBreak was not measured, so it
is not changed; changing it to "every character" without a measurement could make every
InputString return one byte.

## M6 - 13B ClearInBuffer: only the own terminal

Done for the own terminal (probe MC26: the typed-ahead bytes are gone). Any other device is
refused by name; it was not measured.

13B keeps the input of a console fed by a script (a pipe, a file, a MODE file): the console
has no `discard_typeahead` there (commit fb8bfc8). What real SINTRAN III does with 13B while
a program reads from a MODE file was not measured; the ND Linker calls 13B at start and is
run from MODE and job files, so reading the script away cannot be right, but the rule is
not measured.

## M7 - 313B and 66B: the bytes waiting on the console in use (fixed 2026-11-30)

Fixed: `ConsoleIO` has `peek_waiting`, which shows the bytes waiting without reading them and
without waiting; `mon_console_count_input` counts with it (NoInBuffer, and NoUntilBreak with
the break table), and 313B and 66B use it. The stdio console keeps a read-ahead buffer of up
to 4096 bytes (it held one byte), nd500x's telnet console shows its ring, the queued console
its queue, the nd-lang host runtime its own read-ahead buffer. A console without
`peek_waiting` makes both calls refused by name. Under nd500x --monitor with `ABCDEFGHIJ`
piped in, a probe now sees 16 waiting (the ten bytes, CR, and the script's `EXIT` and CR),
11 through the CR after SetBreak 1, then 21B reads 8 and 8 are left (nd-lang `docs/measurements/moncalls-m7-122b-214b-2026-11-30.md` section 1); before,
0 and 0.

Still open:

- How big SINTRAN III's terminal input buffer is was not measured: here the count stops at
  4096 bytes on standard input.
- A pipe or a file counts all the bytes there now, also the next lines of a script. What
  SINTRAN III gives for 313B and 66B while a program reads a MODE or batch file was not
  measured. nd500x's MODE console has no `peek_waiting`, so 313B and 66B are refused while
  a MODE file runs there.

## M8 - made-up answers in calls the ND compiler and linker use (fixed 2026-11-30, two parts open)

Measured under SINTRAN III (nd-lang probes MC30 and MC31, nd-lang
`docs/measurements/moncalls-m8-2026-11-30.md`) and traced under nd500x (which function numbers
the ND tools really call). What the library does now:

- 143B ExecutionInfo: the directory and user index of the current user, from
  `USER-INDEXES.TXT` in the SINTRAN root (`mon_config_get_user_index`). SINTRAN III gives the
  slot of the user entry: SYSTEM 0 (MC25), LANE2 in slot 11B 9 (MC29), M8C in slot 13B 11
  (MC31), directory index 0 each time. A user the list does not name stops the call by name.
  It gave 401B for every user.
- 144B DeviceFunction: every function but 0 stops by name; they gave success without
  doing anything. No traced program calls one: the ND tools call only function 0, on
  DDBTABLES-G06:VTM (LINKER-B01, LED, CONVERT-DOM).
- 144B function 0 on an open disk file, as SINTRAN III (probes MC33 to MC35, nd-lang
  `docs/measurements/moncalls-m9-2026-11-30.md`): DeviceParam1 bytes from the byte pointer,
  DeviceParam2 an output that gets DeviceParam1, the pointer moved on; 1005B for an odd count,
  126B on access 0 and 1, 3B at the end, 22B past the end with the bytes there written. The
  linker opens with access 3 and sets the pointer with 74B first; MC31 had used access 0.
  Access 4 to 9, a count of 0 and a device that is not an open file stop by name.
- 327B FileSystemFunction: function 1 success on an open disk file, function 2 133B on the
  terminal, function 3 as before (MC23); function 2 on a disk file, function 4 and functions 5 to
  13B stop by name. They gave success without doing anything.
- 100B StartRTProgram: 1013B from the ND-500, as SINTRAN III (MC31). It was a stub.
- 320B UELogin: one parameter holding 36 gives 153B, as SINTRAN III for a direct CALLG
  without #MON_P (probe MC36); any other form stops by name. It was a success stub.

Still open:

- 144B: why MC31 got 174B and not 126B on an access-0 file (it passed literal constants as
  DeviceParam1 and DeviceParam2) was not measured.
- 327B function 2 on a disk file: SINTRAN III gave no error return, and the parameter passed
  through #MON_P was not changed. Where the block size goes is not known.
- 327B function 4: five parameters gave 1015B; the form SINTRAN III takes was not found.

## M9 - 70B CallCommand: only CREATE-FILE (2026-11-30)

70B runs a SINTRAN command through the runner the frontend registers (`mon_set_call_command`);
nd500x and the nd-lang host runtime both run `mon_command_run` (`mon_command.c`), which carries
out CREATE-FILE in the forms SINTRAN III was measured with (nd-lang probes MC41 to MC44,
`docs/measurements/moncalls-m10-2026-11-30.md`). Open:

- Every other command stops the program by name. An unknown command under SINTRAN III took the
  error return with 174B and printed nothing (MC43); the library does not copy that, because it
  cannot tell an unknown command from a known one it does not have.
- CREATE-FILE: only the spellings CREATE-FILE and CRE-FI, upper case names and types, no
  `(USER)`, exactly two parameters. A contiguous file's page count is not kept (a host file has
  no pages; SINTRAN III's file holds 0 bytes either way).
- The manual says the program terminates on an error in the command; for FILE ALREADY EXISTS,
  ILLEGAL CHARACTER IN PARAMETER and NOT DECIMAL NUMBER it did not. Other errors not measured.

## M10 - 2B, 22B, 162B: the error answers on the ND-100 differ (2026-11-30)

Measured with an ND-100 MAC program under SINTRAN III VSX/500 L on nd100x (nd-lang probe MONP1,
`docs/measurements/moncalls-nd100-first-2026-11-30.md`); SINTRAN's own text from 64B in quotes.
The success paths agree with the library (`test/unit/test_calling.c`); these error answers do
not, and are not changed yet, because the same work part answers the ND-500 and these cases
were not measured from an ND-500 program:

| Call, device | SINTRAN III (ND-100) | this library |
|---|---|---|
| 2B, 777B | no skip, 123B "NOT OPEN FOR SEQUENTIAL WRITE" | 030B No such device name |
| 2B, 100B (no file open) | no skip, 123B "NOT OPEN FOR SEQUENTIAL WRITE" | 132B No file opened with this number |
| 22B, 777B | no skip, 240B "ILLEGAL DEVICE TYPE" | 030B No such device name |
| 162B, 777B | nothing printed, no skip, 140002B in A | prints the text, status 0 |
| 162B, 100B | nothing printed, no skip, 140002B in A | 174B, status 52 (ND-100: 52 in A) |

Not known: what 140002B means (it is not a code 64B prints a text for); whether an ND-500
program gets the same codes (the next lane-2 probe, with ON ROUTINEERROR to read ErrCode).
