# ndmonlib - open defects

Each entry names the call, what SINTRAN III does, what this library does, and what is
not known. The SINTRAN III results come from nd-lang's probes run under SINTRAN III
VSX/500 L on the nd100x emulator with its ND-5000 (both emulators, no real ND hardware),
written up in nd-lang `docs/measurements/moncalls-lane2-2026-11-30.md`.

## M1 - 313B InBufferState: the break count differs from SINTRAN III

With "QW" typed ahead (no carriage return) and nothing read yet,
`MONITOR_CALL(313B, 1, NoInBuffer, NoUntilBreak)` gave NoInBuffer 2 and NoUntilBreak 1 under
SINTRAN III (nd-lang probe MC23). This library counts up to and including the first CR, so it
gives 0 for "QW". Not known: which characters SINTRAN III counts as break characters for the
terminal of an ND-500 program (the terminal's break setting), so the rule is not changed.
The parameter slots are right since this entry was written (test
`test_inbufferstate_313B_slots`).

## M2 - 122B ReserveResource: no list of the devices that exist

With WaitFlag 1, SINTRAN III gave status -1 for device 511, where there is no device
(nd-lang probe MC24). This library knows no device list: every number below 2048 can be
reserved, so 511 gives status 0. SINTRAN III also gave -1 for the line printer (5), which this
library reserves; who held it there (a spooling program, for example) was not looked at.
With WaitFlag 0 (wait while busy) nothing was measured; the handler still sets K with error
205B for a busy device in that case.

## M3 - 214B GetUserName: not settled

Under SINTRAN III the five-parameter call `MONITOR_CALL(214B, Name(0:31), DirIndex, UserIndex,
RemoteFlag, RemoteSystem(0:63))` raised ROUTINEERROR and wrote nothing for the index pairs
(0,0), (-1,-1), (0,1) and (1,0) (probe MC24), and the one-parameter call stopped with a
protect violation (probe MC22). The error code was not read. This library writes the current
user name at the parameter's address and reports success. Which index values name a user, and
what the error was, is open; the handler is not changed.

## M4 - 21B InUpTo8Bytes reads its buffer at the parameter address

22B and 24B read the address of a [count][address] descriptor, as SINTRAN III does (fixed with
the measurements above). 21B, the input twin, still reads and writes at the parameter address
itself. It was not measured.
