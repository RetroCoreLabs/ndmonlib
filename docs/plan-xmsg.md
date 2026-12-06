# Plan: XMSG in ndmonlib

Next: step 3 - the ND-100 register door for MON 200B (needs the MESAD and RPORT values measured or carved, BUGS.md M59).

This plan holds outstanding work only. Finished steps are deleted from the step list; what they
built is described in the sections above it.

## 1. What XMSG is, in plain words

XMSG is SINTRAN III's message system. A program opens a **port** (a mailbox), takes a **message
buffer** from XMSG's own memory, writes bytes into it, and **sends** it to another port. The other
program **receives** it from its port, reads the bytes, and can send the same buffer back. The two
programs can be on one machine or on two machines joined by a line; the program does not see the
difference. Every program reaches XMSG through one monitor call, **MON 200B**.

A port is known to the outside by a 32-bit **magic number** (system number, port number, a small
changing number so that a closed and reopened port is not mistaken for the old one). A program can
also give its port a **name** (`*TADADM`, `*FA-SERVER`); a name is handled by **XROUT**, a
SINTRAN program that is itself an XMSG user. A program that knows only a name sends a **letter**
to XROUT, which forwards it.

Between machines, XMSG sends **datagrams** over a **link**: an HDLC line (LAPB), or the same frames
byte-stuffed on a serial port or a TCP connection (the nd100x `--hdlc` bridge).

Proof levels used below: **measured** (seen on lane 2 or on the wire, evidence named), **carved**
(read from the real binary, address named), **documented** (manual or ND symbol file, not yet
checked on a machine), **not known**.

## 2. Sources, in the order they decide

| Source | Where | What it settles |
|---|---|---|
| Lane 2 | real SINTRAN III VSX/500 L on nd100x; nd-lang `tools/image/lane2-*.sh` | MON 200B results; nothing measured for XMSG yet |
| The XMSG kernel L03 itself | NDInsight `SINTRAN/XMSG/DOC/COSMOS-RE/ENNS0-Startup-RE-2026-07-23/xmsg-L-binaries/XMSG-KERNEL-L03.BPUN` with `XMSG-SYMBOL-L03.SYMB`, `XMSG-POFTABS-L03.SYMB`, `XMSG-SYSTABS-L03.SYMB` (ND's own commented symbol files) | the real kernel; only the magic-number routines are carved so far |
| The L07 SINTRAN carve | NDInsight `tools/sintran-segment-carver/versions/L-VSX-500/re/mon-analysis/200B-XMSGFunction/` | GOTAB[200B] = 0 (byte-proven); the XMSG worker is not in the SINTRAN image (XMSG is a separate product, loaded on segment 33) |
| ND constants | NDInsight `SINTRAN/XMSG/xmsg-constants.json` (from `XMSG-PL-VALUES-M.INCL`, version M) | every XF/XE/XS/XR/XM number |
| COSMOS Programmer Guide | NDInsight `Operations/Cosmos/ND-60164-3-EN COSMOS Programmer Guide.md` (version J, OCR) | the register contract of each function; summarised in `SINTRAN/XMSG/DOC/XMSG-API.md` |
| Release notes 210373L | NDInsight `Installation/Installation-Description/ND-210373L-EN.md` | sizes (X5PRT, X4MES, X4MMX), XMFIDO, checksum, link states |
| Wire registry | NDInsight `SINTRAN/XMSG/DOC/protocols/*.json`, `PROTOCOLS.md` | every wire field with status and evidence |
| libxmsg (C, MIT) | RetroCoreLabs/libxmsg | byte framing, LAPB, datagrams, Flags1, fragments, XROUT letters, TAD; tested against captures of real ND machines |
| RetroIO C# | RetroIO `Xmsg.*` packages | the first implementation; a reference, not proof |

## 3. The monitor calls

| Call | What | Proof |
|---|---|---|
| MON 200B XMSG | the one entry, ND-100 programs. `T` = function (`XF*`, 0..47) with option bits in the high byte; parameters in `A`, `D`, `X`; status back in `T`: >0 success, 0 not finished, <0 an `XE*` error; `A`, `D`, `X` not kept | documented (guide appendix A; manual ND-860228 p. 570 says only "see the COSMOS guide") |
| MON 512B XMSGCallA, 513B XMSGCallB | the ND-500 doors: re-issue MON 200B for an ND-500 process (its shadow task on the ND-100) | documented (carve folders `512B-XMSGCallA`, `513B-XMSGCallB`); argument shape not measured |

Option bits (bit numbers, version M): XFSYS 7, XFTCM 8, XFSEC 9, XFROU/XFRDI 10, XFFWD 11,
XFBNC/XFRES/XFRMR 12, XFHIP/XFRRO/XFEXC/XFPON 13, XFWAK 14, XFWTF 15 (wait). The same bit means
different things for different functions; the function decides (registry rule: XFHIP and XFRRO
share bit 13, told apart by XFROU).

Function register contracts (documented, guide appendix A, from XMSG-API.md section 3):

| Function | In | Out |
|---|---|---|
| XFOPN 10 open port | - | A = port number |
| XFCLS 11 close port | A = port (0 = default, <0 = all of the task's ports) | - |
| XFGET 2 get buffer | A = bytes (+XFWTF, XFEXC) | A = message id (MESAD) |
| XFREL 3 release buffer | the current message | - |
| XFWHD 5 write first 6 bytes | AD = bytes 0-3, X = bytes 4-5 | length and displacement = 6 |
| XFRHD 4 read first 6 bytes | A = MESAD | AD = bytes 0-3, X = bytes 4-5 |
| XFWRI 7 write | D = count, A = user address, X = displacement (-1 append; odd rounded up) | D = written |
| XFREA 6 read | D = count, A = user address, X = displacement (-1 go on) | D = read |
| XFSND 12 send | AD = magic (-1: reply to the last sender), X = port | - |
| XFRCV 13 receive | A = port (+XFWTF, XFWAK) | T = message type, A = RPORT, D = MESAD, X = bytes (XMTRE: X = reason) |
| XFP2M 23 port to magic | A = port | AD = magic |
| XFM2P 22 magic to port | AD = magic | A = port, D = system, X = index; T 3 system, 2 privileged owner, 1 remote |
| XFRTN 31, XFRRH 32, XFRRE 41, XFWRT 43 | combined forms of the above | as above |
| XFDUM 0 | - | D = configuration mask (bits 10, 11 named in 210373L section 6.1) |
| XFSMC 36 | a list of (T, A, D, X) entries | stops at the first status <= 0 |

## 4. The kernel model

- **System**: one per emulated SINTRAN III; owns the port table, the message table, the buffer
  space, the system number (`XSYID`, base field displacement 60B - carved) and the random seed.
- **Task**: an XMSG user (a SINTRAN program; for an ND-500 process its shadow task). Owns ports,
  messages, a **current message** (the one XFWRI/XFREA/XFSND act on), a **default port** (the last
  opened), and the magic of the last sender (for XFSND with AD = -1). Documented.
- **Port**: 1-based number, 9 bits; a queue of messages; owner task; optional name (XROUT).
  Port block 7 words in the real kernel (carved: `ZCRMG` divides by 7).
- **Magic number** (carved, kernel `ZCRMG` 131055B, `MFM2P` 126774B): A = system number,
  D = (port << 7) | r, r a 7-bit value 1..126 from an LCG `seed = seed * 012465B + 033031B`
  (16 bits; `ZRAND` 131152B), 0 and 127 redrawn. The first seed is read from SINTRAN resident cell
  004137B - its value on lane 2 is **not known** (M58).
- **Message**: a buffer from XMSG's buffer space; max size X4MMX = 4704B (2500) bytes in L
  (documented, 210373L section 1); a length and a displacement; owned by one task, or queued on one
  port. Message types XMTNO 1, XMROU 2, XMTHI 3, XMTRE 4, XMKIK 5.
- **Sizes** (documented, 210373L, VSX L defaults): X5PRT 200B ports, X4MES 400B messages,
  X4TSK 120B tasks, X5MTS 23420B bytes per task, X4BPG 31B pages of buffer space.
- **Secure message** (XFSEC): returned to the sender as XMTRE when it cannot be delivered;
  non-secure messages are thrown away. Documented.
- **Waiting** (XFWTF): the caller sleeps until the operation can finish. In ndmonlib's threads
  model (one central SINTRAN thread owns all state, nd-lang `docs/plan-sintran-state.md` section
  7) a waiting call is handed back to the caller's own thread as "wait", and the central thread
  wakes it when a message arrives. The kernel core never blocks.

The core of this model is in `include/ndmon/mon_xmsg.h` and `src/support/mon_xmsg.c` (test `xmsg`):
ports, magic numbers, buffers, header, write, read, send and receive between tasks of one system.

What is **not known** and stops by name until measured or carved: the value a program sees in A
for MESAD and RPORT (M59), the XFDUM mask, the exact error for each wrong argument where the guide
is silent, the buffer space accounting (XEMFL), and every privileged function.

## 5. XROUT and names

XROUT is an XMSG program in the real system (`XMSG-XROUT-L03.BPUN`, segment 34). Programs talk to
it with letters (4-byte header: serial, service, length; then parameter blocks: number+type,
length, data; even-aligned; documented, guide appendix B). Services needed first: XSNAM 66 give a
name, XSCNM 67 clear it, XSLET 65 send a letter, XSGIN 82 / XSGNM 68 lookups, XSCRS 80 / XSNSP 81
connection ports and seats, XSGSY 75 routing. The seat rule (5PKOC, port close kicks XROUT) is
carved in the xmsg-protocol skill.

**Owner's decision, 2026-12-03: "Own task, real hooks".** XROUT is a separate task (a sintranx
service), not part of the message kernel. It is reached only through XMSG letters, plus exactly the
hooks ND's table file `XMSG-POFTABS-L03.SYMB` names:

- it is woken on a port close (`5PKOC`) and on big link changes (`XL5KR`);
- its routing port is `XRPRT` / `5PROU`;
- it may write the per-system routing records and the link records;
- it sets up its memory allocation at start.

The name table and the routes are XROUT's own, not the kernel's. It can later be swapped for the
real `XROUT-L03` program run emulated, once the kernel is exact. Sources: manual ND-60.134.2
sections 4.4, 4.5 and 4.9; ND's mode file `XMSG-LOAD-L03.MODE` loads XROUT on segment 34 with the
kernel's segment 33 as its second segment.

## 6. The network layer

- **Datagram, Flags1, fragments, ACK, XSGSY answers**: libxmsg `src/libxmsg/xmsg/` (measured
  against captures of real ND machines, see libxmsg tests and `extras/tests/vectors/`).
- **LAPB** (ND dialect, window, retries): libxmsg `src/liblapb/` / `lapb/`.
- **Byte-stuffed framing** (0x7E flags, 0x7D escapes, FCS-16), the same on a serial port and a TCP
  stream; nd100x's `--hdlc` TCP bridge and the real machines escape only 7E and 7D: libxmsg
  `src/libhdlc/byte_frame.h`.
- **Node names and routing**: system numbers (ND-100 serial; ND-500 + 5000), remote names
  (DEF-REMOTE), friend systems (refusal is silence), XSGSY. libxmsg `xrout/`.

Proposal (question for the owner, Q1 below): use libxmsg as a submodule of ndmonlib for
everything below the kernel; ndmonlib's kernel hands a datagram for a remote magic to the node and
takes datagrams from it. The transports (serial port, TCP listen/connect) are host code (sintranx,
nd100x), given to ndmonlib as function tables, so ndmonlib keeps no sockets and no host I/O in
handlers.

## 7. What the programs we must run use

| Program | Binary | What is known |
|---|---|---|
| CONNECT-TO | NDInsight `SINTRAN/XMSG/COS-CONN-TO-E02.PROG` | sends a letter to `*TADADM` on the named system (`DEF-REMOTE` name in the letter body, measured on the wire, `XMSG-API.md` section 5); the MON 200B sequence it uses is **not carved** |
| TADADM | `SINTRAN/XMSG/COS-TADADM.BPUN` | the TAD server; wire side measured (libxmsg `tad/`, TAD registry); MON 200B use **not carved** |
| XMSG-COMMAND | `xmsg-L-binaries/XMSG-COMMAND-L03.PROG` | three MON 200 sites: SAT 1 (XFDCT), SAT 0 (XFDUM), and one general wrapper taking T, A, D from its caller (carved, `XMSG-COMMAND-MON200-CARVE-2026-07-27.md`); which functions reach the wrapper is not known |
| SINTRAN-SERVICE-PROGRAM | on the lane 2 disk | START-XMSG / STOP-XMSG fix the kernel in memory and enable the call (documented, 210373L section 10.9); in ndmonlib START-XMSG is `mon_xmsg_start`; what else it touches is not carved |

The cheapest way to learn each program's function list: a MON 200B trace on lane 2 (nd100x logs
P, T, A, D, X at each MON 200) while the program runs - listed in section 10.

## 8. Threads

One central SINTRAN thread owns MonSystem and the XMSG kernel and runs every call. A user or
program thread hands its MON 200B over and gets back either a result or "wait"; the network
transports run on their own threads and hand received bytes to the central thread. The kernel core
(`mon_xmsg.h`) has no locks and no threads; it is only ever called on the central thread.

## 9. How the hosts hook in

- **nd100x** (`--shell`/`--monitor`): MON 200B through `mon_nd100_calls[0200]`, the register door
  (step 3). Its `--hdlc` bridge is the far end for the TCP tests.
- **nd500x**: MON 512B/513B (step 6). nd500x's own `src/cpu/nd500_xmsg.c` answers NDIX's XMSG ring
  (a different interface: NDIX on the ND-500 talking to the ND-100 kernel); it should become a
  client of this kernel later.
- **sintranx**: owns the central thread; calls `mon_xmsg_start` at start, gives the transports, and
  parks a program thread that got "wait".

Pins: none of the three needs a new pin until step 3 is in; then all three move to that commit.

## 10. Measurements needed on lane 2

1. MON 200B trace (P, T, A, D, X in and out) while CONNECT-TO, TADADM, XMSG-COMMAND and
   SINTRAN-SERVICE-PROGRAM run - the function list each one uses.
2. A MAC probe: XFOPN twice, XFP2M, XFGET 100, XFWRI, XFSND to own port, XFRCV - the values of
   A, D, X (settles MESAD and RPORT, M59).
3. Cell 004137B after START-XMSG (the first seed, M58).
4. The error answers: XFCLS of a port not open, XFRCV on a port of another task, XFGET 0 and 4705.

## 11. Tests

- Unit tests of the kernel core (`test/unit/test_xmsg.c`): two tasks on one system, open, send,
  receive, reply, close; magic numbers against the carved LCG.
- Register-door tests with a fake ND-100 (as `test_calling`).
- Network: two kernels joined by a byte pipe in one test (no sockets); then a TCP test against
  nd100x `--hdlc` with a real SINTRAN III (manual run, not in ctest).
- Every test fails first; ctest plain and with ASan/UBSan.

## 12. Steps, in order

| Step | Makes work |
|---|---|
| 3. ND-100 register door for MON 200B (after M59 is carved or measured) | an ND-100 program in nd100x/sintranx can open, send, receive |
| 4. XFWTF waiting through the central thread (sintranx) | a server that waits for a message |
| 5. XROUT services XSNAM, XSCNM, XSLET, XSGIN, XSCRS, XSNSP in the kernel | named ports, letters, connection seats |
| 6. MON 512B/513B for ND-500 programs | ND-500 programs (PLANC XMP library) |
| 7. Datagrams to and from a remote system through libxmsg (submodule `external/libxmsg`, framing tested against real frames); waits for the measurements in BUGS M79 | two ndmonlib systems exchange a message |
| 8. Transports: TCP listen/connect and serial, in the hosts | sintranx talks to nd100x `--hdlc` and to a real machine |
| 9. What CONNECT-TO and TADADM need (from measurement 1) | CONNECT-TO from sintranx to TADADM on lane 2 and back |
| 10. XMSG-COMMAND and SINTRAN-SERVICE-PROGRAM functions | the operator programs run against it |

## 13. Questions for the owner

- Q1: use libxmsg (same owner, MIT) as a submodule of ndmonlib for the network layer, instead of a
  second copy of the same code?
