# ndmonlib - open defects

Each entry names the call, what SINTRAN III does, what this library does, and what is
not known. The SINTRAN III results come from nd-lang's probes run under SINTRAN III
VSX/500 L on the nd100x emulator with its ND-5000 (both emulators, no real ND hardware),
written up in nd-lang `docs/measurements/moncalls-lane2-2026-11-30.md` and
`docs/measurements/moncalls-lane2-break-2026-11-30.md`.

## M2 - 122B ReserveResource: no list of the devices that exist

With WaitFlag 1, SINTRAN III gave status -1 for device 511, where there is no device
(nd-lang probe MC24). This library knows no device list: every number below 2048 can be
reserved, so 511 gives status 0. SINTRAN III also gave -1 for the line printer (5), which this
library reserves; who held it there (a spooling program, for example) was not looked at.
With WaitFlag 0 (wait while busy) nothing was measured; the handler still sets K with error
205B for a busy device in that case.

Measured since (probe MC28, nd-lang `docs/measurements/moncalls-m7-122b-214b-2026-11-30.md` section 2): the input part, WaitFlag 1, every number from 0
upward, each one reserved released at once with 123B. 549 numbers gave status 0 (the list is
in the 122B YAML file and the measurements file), every other number below 1794 gave -1, none
took the error return; right after 1794 SINTRAN III itself stopped (Sintran halt in ERRFATAL).
Open: the output part, the numbers above 1794, and which number stopped SINTRAN. A -1 does not
tell a device that does not exist from one another program holds (the line printer), so the
list is the state of that running system, not only its devices. Not changed in the library.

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

## M8 - answers that are still made up, in calls the ND compiler and linker use

Measured on SINTRAN III but not changed in this library, because PLANC-500 G and LINKER-B01
call them (a refusal would stop every compile and link under nd500x) and the right answer
needs data the library does not have (nd-lang `docs/measurements/moncalls-m7-122b-214b-2026-11-30.md` section 4):

- 143B ExecutionInfo: the user index is 401B for every user; SINTRAN III gave 0 for SYSTEM
  (probe MC25) and 9 for user LANE2 (probe MC29). Mode 0 and devices 1, 1 are right for an
  interactive program.
- 144B DeviceFunction and 327B FileSystemFunction answer success for function numbers they
  do not carry out (327B function 3 is measured and right). Not measured.
- 320B UELogin: registered validated, a stub. Not measured.
