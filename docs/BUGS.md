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
