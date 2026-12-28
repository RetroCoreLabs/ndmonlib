# ndmonlib - open defects

A change to how a SINTRAN III command behaves also updates its section in nd-lang `docs/plan-sintran-commands.md`, in the same commit (fixed items deleted, never ticked).

Each entry names the call, what SINTRAN III does, what this library does, and what is
not known. The SINTRAN III results come from nd-lang's probes run under SINTRAN III
VSX/500 L on the nd100x emulator with its ND-5000 (both emulators, no real ND hardware),
written up in nd-lang `docs/measurements/moncalls-lane2-2026-11-30.md` and
`docs/measurements/moncalls-lane2-break-2026-11-30.md`.

## M266 - Which units SET-ERROR-DEVICE takes is not built; units other than the measured ones stop by name (open, 2026-12-28)

- [V] The number is read as CLPAR reads it, decimal the default: lane 2 boot 760 (MON lane low, row new-planc
  tools/image/lane2-commands/MLB-DDSED.cmds, probe MSEE, WSL ~/mlow-keep/b760-transcript.txt), SYSTEM. At the @ prompt
  SET-ERROR-DEVICE 36D, 39D, 44B and 1 each gave an empty line and the prompt; GET-ERROR-DEVICE then gave 36, 39, 36
  and 1. Through 70B 36D, 36, 39D, 44B, 1D, 39 and 1 came back at P+1 with nothing printed, GET giving 36, 36, 39, 36,
  1 and 39. Both paths now read the number with decimal_or_d (mon_command_line.c).
- [OPEN] Which units are taken. Taken: 1, 36, 37, 39; ILLEGAL UNIT: 0, 31 (37B), 200. The code keeps those values and
  stops by name for any other unit (at the @ prompt any unit but 1). ENABLE-TERMINATION-HANDLING looks its number up in
  the device table DV000 and checks the datafield with GBTIN (new-planc
  docs/measurements/enable-termination-number-carve-2026-12-28.md); whether SET-ERROR-DEVICE does the same is NOT
  VALIDATED: its ILLEGAL UNIT branch is to be read in the carve, then a lane-2 row with a terminal unit, a unit whose
  datafield is not a terminal and a unit with no entry.

## M265 - The user an RT program's session holds is not measured; RT's rights come from one helper (open, 2026-12-28)

- [V] An RT program has user RT's rights for 44B: lane 2, NOTIS lane row new-planc
  tools/image/lane2-commands/RT44.cmds (MON lane low boot 767, WSL ~/mlow-keep/b767-emulator.err), RT RT44 by SYSTEM:
  44B of "SYSTEM'" and of "RT'" took the skip return with the entry, "NOSUCH'" P+1 with 047B. File opens from an RT
  program are user RT's too (nd-lang probes MONDA, MONDB). Both now go through mon_session_rights_user (mon_session.h):
  "RT" when rt_program is set, else the session's user. This is what the User Environment profile server UEXPS needed
  (sintranx gave it 025B for "SYSTEM'").
- [OPEN] What user an RT program's session holds on SINTRAN III is not measured. sintranx gives every RT session user
  GUEST (its nd100 run library), a value nothing measured backs. A reader of the session's user (MonSession.user,
  mon_config_get_current_user) that an RT session reaches, other than the rights helper, should stop by name rather
  than answer as GUEST; that sweep is not done. Boot 767's 214B (T 0, A 0) gave P+1 250B, the same as a terminal
  program in boot 748, so it says nothing about the RT session's user.

## M264 - A remote file name (<channel>.<file>, for example KARK.(OTS-CRS-BRF-1)HELP-PICD01) stops by name; remote access is parked until the network phase is decided (open, 2026-12-28)

Where it came from: the app lane ran (OTS-CRS-SOURC-1)LOAD-PICDISP-01:MODE on sintranx m37. RT-LOADER stopped at
"LOAD KARK.(OTS-CRS-BRF-1)HELP-PICD01,,,,," with "LOAD with no file or more than three parameters (not measured)".
That stop comes from the five commas (src/support/mon_rt_loader.c load(): cut() makes 6 fields), not from the name.

Read:
- [V] ND-60.134.2 (SINTRAN III Communication Guide) page 31: "the syntax of a remote file name is: <channel
  name>.<local file name>", for example KANAL4.(SYS)FTNLIBR:BRF and CHANNEL-1.(PACK-ONE:PER)FILA:SYMB;2. Only one
  level of remote connection. The file number from a remote open is the channel's logical device number.
- [V] ND-60.051.8 (RT Loader) page 46: the loader's file names may be "in remote computer systems".
- [V] ndmonlib's path code (src/support/mon_path.c) has no remote or channel handling.

Decision: remote file access is network work, parked until Ronny decides the network phase (plan Phase 4).

Built (2026-12-28): the stop by name. One helper in src/support/mon_path.c, is_remote_name (one or more name
characters at the start, then '.', then more), used by the two places every file name goes through: the name check
(check_name, so mon_check_sintran_name, _dir and the file layer's lookups) and mon_translate_path. All give the
same text, "a remote file name (<channel>.<file>): not measured, remote file access is not built". A name that
starts with '.' is no channel name and keeps 021B (M70 case 27). Changed with it: DELETE-FILE M70-K.DATA was
expected to give 021B, an inference from cases 27 and 28 (mon_path.h), not a measurement; it now stops by name.
Test: test_mon_handlers test_remote_file_name_stops (failed before) and the DELETE-FILE list.
Open: what real SINTRAN does with such a name, with a channel of that name and without; measure on lane 2 when the
network phase is decided.
The empty-field case (LOAD file,,) is a separate question, measured by the app lane's row MLA-PICD1.

## M263 - 370B from an ND-100 program: SINTRAN III L07 sends it to its error routine; ndmonlib has no entry and stops by name (open, 2026-12-28)

Where it came from: NOTIS DRAW3-B04 has one 370B site in a static scan of the program file (new-planc
docs/measurements/notis-lane-2026-12-23.md, DRAW section). A static site can be a data word that looks like MON, so it
is not proof that the program makes the call. No lane-2 run has shown a program reach it yet (rows NOTIS-DRAW1 and
NOTIS-DRAW3, boots 744/745).

Read in the L07 carve:
- [V] No call YAML exists (metadata/calls has no 370B file), and the carve's MON-CALL-INDEX has no row for it.
- [V] The level-14 table (MGOTA 071233B in 026-S3IMPIT) gives 072163B for 370B, not MFELL 072114B. So the call never
  reaches the monitor call table on level 2. The monitor call table (MCTAB 005620B in 044-S3IDPIT) word for 370B is 0.
- [V] 072163B (symbols OPSCR / LAPRO) is the same entry for 163B and for 346B-372B (kernel browser, L07). Its code:
  A := T, a call to 9ERR 012210B (resident, SYMBOL-1-LIST), F stored, then a jump through 072262B (072126B).
- [I] 9ERR is SINTRAN's error routine, and this shared entry is the path for monitor call numbers that do nothing on
  this system. What the program then gets (an error message, the program ended, or a return) is not read and not
  measured.

ndmonlib today: [V] no entry in the ND-100 call table, so the call stops by name ("not built").
To do, only after a lane-2 run shows a program reaching it: measure what real SINTRAN does (message text, whether the
program goes on), then the YAML, a failing test, and the handler.

## M262 - 204B from an ND-100 program: SINTRAN III L07 runs BRPNT in 025-S3IRPIT; ndmonlib has no entry and stops by name (open, 2026-12-28)

Where it came from: NOTIS DRAW1-B04 and DRAW3-B04 have three static 204B sites each (same scan as M263, same warning:
a site is not proof of a call). No lane-2 run has shown a program reach it yet.

Read in the L07 carve:
- [V] No call YAML exists. The carve's MON-CALL-INDEX lists 204B with worker BRPNT 104554B (025-S3IRPIT), no folder
  (not analysed). The level-14 table gives MFELL 072114B, so it is a normal call passed to level 2, and the monitor
  call table word is 104554B.
- [V] BRPNT's first words, as listed: LDA I through 104746B (004004B), a SKP on A, a jump to 104777B; then calls to
  000374B and (after SAA 4, MST PIE) to 021154B with A from 004010B (CURPR); X from 004007B and its word 21 kept at
  104553B; then four LDDTX/STD pairs copy 8 words to ,B 0-7. Which way the first SKP goes is not read.
- [I] The name BRPNT (SYMBOL-2-LIST) and the kernel browser's "MON 204B handler" suggest a breakpoint call used by a
  debugger. What it does, its calling form (registers in, registers out, return to P+1 or P+2) and what real
  SINTRAN returns are not read and not measured. The ND-60.133 Real Time Guide lines that name 204B are about a
  segment number and device 203B, not this call.

ndmonlib today: [V] no entry in the ND-100 call table, so the call stops by name ("not built").
To do, only after a lane-2 run shows a program reaching it: carve BRPNT to its returns, measure on lane 2, then the
YAML, a failing test, and the handler.

## M261 - 203B from an ND-100 program: the L07 monitor call table has no worker for it; ndmonlib has no entry and stops by name (open, 2026-12-28)

Where it came from: NOTIS DRAW1-B04 has one static 203B site (same scan as M263, same warning). No lane-2 run has
shown a program reach it yet.

Read in the L07 carve:
- [V] No call YAML exists, and the carve's MON-CALL-INDEX has no row for 203B.
- [V] The level-14 table gives MFELL 072114B, so the call is passed to level 2 (CALLP 032201B). The monitor call table
  word for 203B (005620B + 203B = 006023B, read in 044-S3IDPIT.bin) is 0.
- [I] CALLP tests the word it fetched (JAZ at 032204B), and the symbol ILMER follows at 032214B, so a 0 word most
  likely leads to an "illegal monitor call" error. The path from the JAZ to that error is not read, and what the
  program then sees is not measured.

ndmonlib today: [V] no entry in the ND-100 call table, so the call stops by name ("not built").
To do, only after a lane-2 run shows a program reaching it: measure the real answer (message, program ended or not),
then the YAML, a failing test, and the handler.

## M260 - A user switch kept after a program is stopped: real and ndmonlib keep the new user after a normal end and after ESCAPE; other stops not measured (open, 2026-12-28)

**Seen** (app lane, sintranx m37 run ~/app-keep/sys-t15c-37; MON lane low read it): after UE-INSTALL-C01, the closing
WHO-IS-ON shows terminal 36 as SCRATCH. [V] The installer's last program (UE-INSTALL-C-...-T36-9.LOG) made call #45,
NewUser (MON 241B) to SCRATCH, then sintranx stopped the program at its GetDirEntry (MON 244B) STOP for directory 50B
on the floppy. OldUser (MON 242B) never ran, so the session user stays SCRATCH (mon_241B_NewUser.c sets it; only
mon_242B_OldUser.c puts it back). [V] This is not the SCRATCH- name rule (M257).
- [V] A normal end (MON 0) with no OldUser keeps the new user on real SINTRAN: lane-2 boot 748 (row new-planc
  tools/image/lane2-commands/MLB-NUAB.cmds, SYSTEM, PMONUS key H = NewUser to RT, skip return A=1, then MON 0):
  WHO-IS-ON then gave "===> 1 RT" (~/mlow-keep/b748-transcript.txt). sintranx does the same.
- [V] A program ESCAPEd after a NewUser keeps the new user on real SINTRAN too: lane-2 boot 761 (row new-planc
  tools/image/lane2-commands/MLB-NUAB2.cmds, a fresh boot, SYSTEM on terminal 1, WSL ~/mlow-keep/b761-transcript.txt):
  PMONUS key H (241B to RT) skip with A 1, key U (214B, T 0, A 0) P+1 with A 250B (214B answers by index, not by the
  session user), ESCAPE: USER BREAK AT 4B, then WHO-IS-ON "===> 1 RT". ndmonlib does the same: the user break
  (mon_end_program_user_break) does not touch the session user; test_sessions.c "NUAB2" proves it.
- [OPEN] A program stopped by other means (a fatal error, a STOP by name, ABORT from another terminal) after a NewUser:
  not measured.
- [I] On real SINTRAN the installer would not have stopped at that 244B, so it would have run its own 242B; the 244B
  STOP is the first fault here.

## M259 - LED-FORTRAN-A01 on terminal type 2: after the error text, real waits for a terminal line; sintranx not yet compared (open, 2026-12-28)

**Read in lane-2 boot 727** (MON lane high; row MHR-LEDT2, LED-FORTRAN-A01 on HELLO500, terminal type 2;
~/mlow-keep/b727-emulator.err). [V] = read in that log, [I] = worked out, [OPEN] = not known.
- [V] After the 334B for 10033B (answered, see M30), LED made 504B OutputString (3 arguments, the last holding CR LF),
  then 503B InputString (14 arguments: device 1, 75B bytes at most; its buffer still held "EXIT"), resume address
  0x0803F10E.
- [V] No answer to that 503B is in the log before the row's recovery. After it only the swapper's own calls and
  mailbox traffic follow, ending in MICFU 30B messages with STOPR 0x000E.
- [V] The recovery printed "*** N500 USER BREAK WHEN EXECUTING MONITOR CALL AT: 1 770416B ***". 0x0803F10E is segment 1,
  address 770416B, the 503B's resume address. So LED was waiting in 503B for a line from the terminal when the break
  came.
- [V] Corrected 2026-12-28: LED did take the EXIT. Its last three 503B calls read "HELLO500" CR, "HELP" CR and "EXIT" CR
  (each byte with its parity bit; log lines 199701-200034). Straight after EXIT came the 334B for 10033B (line 200118),
  then 504B with CR LF, then the 503B that waited. So on terminal type 2 LED's EXIT fails with error 10033B: LED fetches
  the text, prints only CR LF and waits for another command. On type 93 (boot 588) EXIT gives "<Exit LED Editor>".
  [I] Why EXIT fails on type 2 is LED's own code, not a monitor call question. The line end CR is enough (HELLO500 and
  HELP were read the same way).
- [V] The MON 377B logged after the 503B is the ND-500 swapper's own call, not LED's: it comes from 0x08008255 in the
  swapper (segment 1, X5CPU 0, its own trap block at 0x14F000), and the boot log has 717 of them. [I] By the swapper
  carve (NDInsight SINTRAN/ND500/swapper/swapper-k01-handlers.md section 2), sub-function 1 is how the swapper waits
  for its next message. No 377B YAML exists in ndmonlib; it is not a call a program makes.
- [OPEN] sintranx: m37 stops at that 334B (fixed in 4de61c9a). With m39 sintranx should answer the 334B, write CR LF
  and wait in 503B for the next line, as real did; that compare is what is left.

## M258 - A domain load that could not be counted made every later domain file's count unknown (fixed 2026-12-28; the owner of a :PSEG/:DSEG standard domain stays open)

**Found** (MON lane high) in sintranx m37 run sys-t13-m37, logged in as SYSTEM on a fresh test root. The session
defined LINKAGE-LOADER as a standard domain from (DOMAIN-USER)LINKAGE-LOAD-H02, a :PSEG/:DSEG pair with no :DOM,
and ran it. Later the 215B walk of the installer INST-BASY-I04 stopped at (SYSTEM)AUTOMAKE-500-C00:DOM with "the
placed domain's file (SYSTEM)DESCRIPTION-FILE:DESC is not there". That file was not in the fresh root when
LINKAGE-LOADER was placed. SET-DOMAIN "APPQM-N", inside the same LINKAGE-LOADER run, made it later ("The
DESCRIPTION-FILE will now be initialized").

**Cause, read in the code.** mon_file_domain_loaded (src/support/mon_file_table.c) kept the reason of a failed
count in one string, g_domain_count_why, that was never cleared. Once it was set, file_info gave every :DOM, :PSEG,
:DSEG and :DESC file's open count as unknown for the life of the process, including files the failed load never
named. An "unknown" that outlives its cause is a wrong answer.

**Fixed.** The failed load's own files (its :DOM, or its DESCRIPTION-FILE:DESC, :PSEG and :DSEG) are kept in a
table with the reason, and only those counts are unknown. If more than 256 such files pile up, every count is
unknown again, by name. Test: test_command_files "a domain count that fails makes only its own files unknown"
(OTHX:DOM, which the failed load did not name, is known, 0; it failed 3 checks before the fix).

**Open, not measured: which directory SINTRAN III counts a :PSEG/:DSEG standard domain through.** sintranx
(src/subsys/nd500/nd500_domain.c, the standard-domain path with no :DOM) gives such a domain old format with the
logged-in user as owner, so ndmonlib looks for (SYSTEM)DESCRIPTION-FILE:DESC, not (DOMAIN-USER)'s. Whether real
reads the logged-in user's description file, the segment owner's, or none, and so whether real would have needed
(SYSTEM)DESCRIPTION-FILE:DESC there at all, was never measured. A lane-2 row is needed: DEFINE-STANDARD-DOMAIN of
a :PSEG/:DSEG domain owned by another user, run it, then read the open counts of both users' DESCRIPTION-FILE:DESC
and of the :PSEG and :DSEG.

## M257 - Names that start SCRATCH-: four places still treat them apart, not measured (open, 2026-12-28)

**SINTRAN III** (lane 2 boot 714, row MLB-SCRN, base8, user SYSTEM): CREATE-FILE SCRATCH-TEST:DATA,0 made
(PACK-ONE:SYSTEM)SCRATCH-TEST:DATA (file 132); LIST-FILES (SCRATCH)SCRATCH-TEST and (SCRATCH)SCRATCH- listed
nothing; the pack's SCRATCH-SEG-01:PSEG and :DSEG are SYSTEM's (files 59, 60). So such a name is the maker's file,
like any other name.

**Fixed with this entry:** `mon_translate_path` sent a SCRATCH- name with no user given to user SCRATCH (from the
first commit, not measured). It now goes to the current user (test_file_rights: SCRATCH-TEST:DATA, and NC's
SCRATCH-00001:CAT in the own folder).

**Not measured, still keyed on SCRATCH-:**
- `mon_path.c` (the SYSTEM-candidate test): a SCRATCH- name is never looked for in SYSTEM;
- `mon_file_table.c` near 2788: the same exemption in the SYSTEM scan;
- `mon_file_table.c` near 2876: no access check for a SCRATCH- name;
- `mon_221B_CreateFile.c` `is_scratch_file`: the replace handling of a SCRATCH- name.
Whether real SINTRAN treats these names apart in any of these ways was not read or measured.

## M256 - ENABLE-TERMINATION-HANDLING of a terminal nobody uses, with a termination defined: where SINTRAN keeps it is not modelled (open, 2026-12-28)

Measured on lane 2 boot 690 (row MHR-ETHN, SYSTEM on terminal 1, nobody logged in on terminal 36), after
`DEFINE-TERMINATION-HANDLING,B,LIST-FILES HELLO`: `ENABLE-TERMINATION-HANDLING BACKGROUND,36,USER-BREAK` and
`BACKGROUND,36D,USER-BREAK` each printed CR LF, `USER-BREAK TERMINATION ENABLED`, CR LF, CR LF, as the own terminal
does. SINTRAN keeps that setting for terminal 36, which has no session in ndmonlib (the own terminal's is
`MonSession.bg_term`). Printing the line without keeping the setting anywhere would be an answer with nothing
behind it, so the form stops by name (mon_command_line.c termination_handling). Not known: where SINTRAN keeps it
for a terminal with no one logged in, and what a later log-in or background program on that terminal sees. The
other boot 690 forms (1D, 3777D, DISABLE of the own terminal) are built.

**2026-12-28 (lane 2 boot 710, row MHR-ETHB, MON lane high):** with a termination defined, 39, 39D, 47, 15 and 17B
(terminals 47B, 47B, 57B, 17B, 17B, nobody on them) also printed USER-BREAK TERMINATION ENABLED, so they stop by name
here too. The same boot settled the number base: no ending and D are decimal, B is octal (1B was the own terminal;
8, 17 and 15B are no terminal and printed NO BACKGROUND PROGRAM DEFINED!). ndmonlib now reads the number with S3CP's
CLPAR reader.

## M255 - RT-LOADER WRITE-SEGMENT 0: ndmonlib keeps no RT common area, so the listing is not given (open, 2026-12-27)

Measured twice on lane 2 as SYSTEM in the RT LOADER (nd-lang command file MWS0 2026-12-23, and boot 627 row
MHR-RTWS0 2026-12-27, the same bytes): `WRITE-SEGMENT 0,,` printed CR LF, then these three lines, each ending CR LF,
then the `*` prompt:

    RTCOMMON LOGICAL ADDRESS AREA ON PIT.1:  164000 177777
    FIRST PHYSICAL PAGE IN RTCOMMON:          14072
    NUMBER OF PAGES IN RTCOMMON:                  6

`WRITE-SEGMENT 0` with no commas asked `OUTPUT FILE: ` (boot 627; what follows the answer was not measured).

The address range and the page count were set when the pack's SINTRAN was generated. The physical page is where that
SINTRAN put the area in its own memory. ndmonlib has no RT common area (MON 406B AccessRTCommon is not built, and
its worker has not been carved), so printing these lines would copy another machine's answer. WRITE-SEGMENT 0
stops by name (mon_rt_loader.c). Whether ndmonlib should keep an RT common area is new-planc question 64 for Ronny.

**2026-12-28, where the three values come from: the L07 carve (MON lane high).** [V] = read in the L07 bytes, [I] = read in
the NPL source only (a different revision) or worked out.
- Boot 718 (row MHR-RTWS1, base8): `WRITE-SEGMENT 0` asks `OUTPUT FILE: `, and an empty answer prints the same three
  lines and the `*` prompt. `WRITE-SEGMENT 0,,` prints them at once, with no question. [V, lane 2]
- The size: CCNOX = 117552B holds 000006 in 044-S3IDPIT (and in its save copy 053-S3SDPIT). CCSTART = 117553B holds 0
  there, meaning no fixed first physical page was given. [V] The generation file sets CCNO:000006 ("6K RTCOMMON IF 12
  SIBAS PROCESSES"; 0.SIN-GEN.NPL line 421) [I].
- The code that places it, XOVF1, is in the resident code at 044353B (SINTRAN-DATA_commoncode). [V] `LDA I` of the
  pool word 044421B = 117552B (CCNOX), `JAZ`. Then the first CCTAB word. Then `LDA I` of 044422B = 117553B (CCSTART),
  `JAF`. If CCSTART is 0: `LDA ,B -167` (the last physical page), `LDX I` CCNOX, `JPL I` to 057652B (YGETAREA, [I] by the
  NPL), `JPL I` 044424B (the error stop, [I]), `SUB I` CCNOX, `AAA 1`, `STA I` CCSTART (044366B-044371B). So CCSTART =
  the last physical page - 6 + 1. Then 200B - CCNOX + 161000B and the loop at 044400B-044407B, which fills one CCTAB pair
  (logical page word, physical page) for each page. This is the same as XOVF1 in PH-P2-OPPSTART.NPL lines 625-632.
- Lane 2's memory: machine.ini (new-planc tools/image/lane2-lib.sh) has [mfbus] base_page 04100B and part 0
  pages 4096. 04100B + 10000B = 14100B, so the last physical page is 14077B [V, config]. 14077B - 6 + 1 = 14072B, the
  FIRST PHYSICAL PAGE that boot 718 printed. That the start-up's last physical page (B-167) is 14077B on that machine
  was worked out from the config, not read live [I].
- The logical area: 164000B is page 72B, so 164000-177777 is pages 72B-77B, which is 6 pages. The CCTAB word is
  161000B + 200B - 6 = 161172B. How "PIT.1" and page 72B are taken from it (ARTFPAGE = 004270B, ARTLPAGE = 004271B,
  set at 051744B in the NPL) was not read in the bytes [OPEN].
- So for a build: the size comes from the generation (6), the logical pages are the top 6 of the 64 (72B-77B), and
  the physical start depends on how much memory the machine has. sintranx has no model of physical memory, so this
  stays open, behind question 64.

## M254 - ERROR 24: the error device's block is measured for PRIVILEGED INSTRUCTION only (open, 2026-12-27)

- **What SINTRAN III does.** Lane 2 boot 11 (MON lane low, INSTALL-FH-C01, user SYSTEM on terminal 1, error
  device 1): after "  ERROR 24 AT  24373; PRIVILEGED INSTRUCTION" and the @, the console got "ERROR   * 15B:44B *
  <date> * BAK01.24373B", "SINTRAN III Runtime System", "Privileged instruction", with no fourth line.
- **What this library does.** mon_nd100_error24 stores that block for the host (mon_error_report_take) for
  PRIVILEGED INSTRUCTION from a background program with error device 1 (test_sessions.c). For ILLEGAL
  INSTRUCTION, and for any case mon_runtime_error_block does not take as measured (another error device, an RT
  program), it stores no block and writes a WARN log line naming BUGS M254: there is no MonContext at that point
  to stop the program by name.
- **Open.** Measure on lane 2 the block after ERROR 24 ILLEGAL INSTRUCTION (code, text and whether a value
  line follows), and the privileged case from another error device.

## M250 - LIST-REENTRANT with ND-500 standard domains defined stops by name: real SINTRAN prints one table in the order made, the two kinds mixed (open, 2026-12-27)

Measured on lane 2 (MON lane low boot 472, new-planc row MLB-DSD18B, NLL.IMG, WSL ~/mlow-keep/b472-transcript.txt):
LIST-REENTRANT printed, under its heading, ND-500 STANDARD DOMAIN: CAT-CAT5-B, ND-500 STANDARD DOMAIN: NC-A, then the
subsystems BACKUP-SYSTEM-I (0B 1B 130B) and ND-500-MONITOR (11B 11B 132B), then ND-500 STANDARD DOMAIN: LINKAGE-LOADER;
after DEFINE-STANDARD-DOMAIN DSDTYPED and DSDBARE those two came at the end. So it is one table in the order the entries
were made, the two kinds mixed, new entries last. The order the pack's own entries were made in is not known.

Not built: ndmonlib keeps the subsystems (SEGMENTS.JSON) and the standard domains (SINTRANX/STANDARD-DOMAINS.json)
apart, with no order between them. Keeping one would need a field in the shared structs MonReentrant and
MonStandardDomain and in both files, an interface change that waits for Ronny (plan page Q138). Until then
run_list_reentrant (src/support/mon_command_line.c) keeps its stop by name when both kinds are there; one kind alone
prints in its stored order.

## M249 - 60B 161B (DEFINE-STANDARD-DOMAIN on a :DOM) with a 14-character name stopped by name (fixed, 2026-12-27)

What happened: sintranx m26, IN-FORT-XX-K02 (WSL ~/app-keep/sys-f5k26b-m26, ND-500-MONITOR log T36-1, call #139): the
list 000161 000525 011105 000000 000027, the record 046111 047113 040507 042455 046117 040504 042522 023400 000000 130000
006721 130041 051420 ("LINKAGE-LOADER'"). m26 stopped at "a name not ended within the record's words 0-6"; after e88e5cf
the name was taken (bytes 0-14, measured for 127B, boot 376), but 161B then stopped at "record words 7-8 not 0 0", as only
short names were measured for 161B. The program after it then stopped too (321B), as a knock-on.

Measured on lane 2 (MON lane low boot 481, new-planc row MLB-DSD19, NLL.IMG, WSL ~/mlow-keep/b481-transcript.txt and
b481-emulator.err): DEFINE-STANDARD-DOMAIN DSD14CHARNAMEX and DSD13CHARNAME on (SYSTEM)CAT-CAT5-B06:DOM each gave the
skip, A 0, and both were listed after; LINKAGE-LOADER again gave "Name already used", P+1 with A 002102B. The real record
words were NOT seen (no debugger, the MON trace has the registers only); the only 14-character 161B record seen is m26's.

Built, as the name rule: one name reader for 127B and 161B (the apostrophe within bytes 0-14); a name whose apostrophe is
in word 7 is a 14-character name and is accepted for 161B. The bytes after it in words 7-8 are not measured: anything but
0 there stops by name. Test: test_mon_handlers, "a 14-character name, the apostrophe in word 7" (failed before) and "a
byte not 0 after it". Open: a 15-character or longer name (row MLB-DSD17, boot 456).

## M248 - 60B 132B (LIST-STANDARD-DOMAINS) printed ":DOM:DOM;1" for a :DOM domain defined with its :DOM typed (fixed, 2026-12-27)

Measured on lane 2 (MON lane low boot 472, new-planc row MLB-DSD18B, WSL ~/mlow-keep/b472-transcript.txt):
DEFINE-STANDARD-DOMAIN DSDTYPED (SYSTEM)CAT-CAT5-B06:DOM and DSDBARE (SYSTEM)CAT-CAT5-B06 both list
"(PACK-ONE:SYSTEM)CAT-CAT5-B06:DOM;1" on the program and data lines, the type once. ndmonlib kept the file as typed and
added the type again. Built: std_domain_line_file drops a typed :DOM on a :DOM domain; any other type, a type on a
:PSEG/:DSEG pair, or a version stops by name (not measured). Test: test_mon_handlers, "lists the type once (boot 472)"
(failed before) and "another type typed".

## M247 - 213B GetDirUserIndexes: a "." in the name gives error code 000260 on a machine with no remote system (built); what a machine with a remote system set up answers is not built (open, 2026-12-27)

Measured on lane 2 (SINTRAN III VSX/500 L on nd100x, base8, SYSTEM on terminal 1), MON lane high's probe M213A
(new-planc `tools/image/nd100-probes/M213A.MAC`, row `lane2-commands/MHR39.cmds`, boot 460): SET-PAR:@DA', @DA',
SY@STEM', SY;STEM' and SY*STEM' came back at P+1 with A 021B; SY.STEM' at P+1 with A 260B; system' took the skip with
T 0, as SYSTEM'. SET-PAR:@DA' is the text DS-SERVICE-D04 built on sintranx m30; that came from the run's set-up (a
user with 0 reserved pages made the install script write an empty directory), not from this call.

- **Built:** MUIDI (L07 006-S3FS 105012B) calls FLPAR 046231B at 105104B with A = 043334B (kind "SU", user name). With
  kind U, FLPAR's loop sends every byte outside letters, digits, "-", "'" and ":" to 046616B -> 047031B (046466B-046471B),
  A 021B at P+1. So "@" ";" "*" '"' "(" ")" all give 021B. '"' and ")" follow from the carved test and were not measured.
  Lower case takes the skip as upper case (measured; whether GETCH 030062B raises it was not carved).
- **Built:** a "." is found first by REMCH (061451B, called at 105036B), which reads the whole name up to "'". MUIDI then
  takes the remote-system path (FLPAR kind "SF" at 105044B, then FILUS 020274B with X = 13). Row MHR40 (probe M213B,
  boot 475, WSL ~/mlow-keep/b475-transcript.txt): .SYSTEM', SY.STEM', A.SYSTEM', NODEX.SYSTEM', SYSTEM.SYSTEM', .' and
  SY.STEM.X' all gave P+1 with A 260B, D T X as loaded; SYSTEM' took the skip. The debugger read of boot 499 (WSL
  ~/mh-keep/b499-dbg.txt and b499-ring.json) shows why: FILUS switches PCR to page table 3 (020360B), loads X from word
  112 (020473B = 026001B) and reads ,X 0 with SSPTM cleared, which gives 146142B. SKP IF DA GRE 0 at 020365B fails, so
  020572B does LDA 34 (260B), STA ,B 2 and the call returns at P+1 (105060B). Routine 13 of segment 22B never runs and
  the name after the "." is not looked at. ndmonlib answers 260B for every name with a ".".
- **Open (note):** the word read at 026001B on page table 3 is 146142B on this pack, which has no remote system. On a
  machine with a remote system set up it would be something else and FILUS would run routine 13 (segment 22B, not
  carved). sintranx has no remote systems, so no answer for that case is built and none can be reached.

## M226 - PED-ENG-J's files on sintranx: the host bytes have bit 7 on some bytes in one file and none in another, while both read back in the guest with even parity; what SINTRAN III stores is not measured (open, 2026-12-25)

What happens (documentation lane, sintranx m8 md5 7373c7de, user SYSTEM, terminal 1, no terminal type set,
2026-12-25; its root is deleted):
- Run A: "PED-ENG-J", then one send "\rFIRST LINE\rSECOND LINE", then 1DB (TDV HOME), then one send
  'W "DOC-PED-2"' with RETURN ("2 lines written (25 bytes)"), then E. The host file SYSTEM/DOC-PED-2.SYMB is plain
  7-bit ASCII with CR LF.
- Run B: "PED-ENG-J", RETURN, then 11 lines (MODULE SUMMER ... ENDMODULE) with each character sent on its own 20 ms
  apart, then 1DB, then "W SUM:SYMB", then E. The host file SYSTEM/SUM.SYMB has bit 7 on some bytes.
- In the guest both read back with even parity on every byte: LOOK-FILE-2244E, OPEN DOC-PED-2,,R, DUMP 0,1,13 gave
  143311 151123 152240 146311 047305 106412 051705 ("FI" 306B 311B); OPEN SUM:SYMB,,R, DUMP 0,1,7 gave
  046717 042125 146305 120123 052515 046705 151215.
So the guest sees the same either way, and only the host copy differs with how the keys arrived. Not known: what
SINTRAN III stores on disc for a PED file (parity or not), and where sintranx's mix comes from (what 1B gives PED
for a key alone against a key in a burst, and what the file layer does to the parity bit on write and read).

Next: a lane-2 row (MON lane low, boot 8a): run A and run B as above, then the same LOOK-FILE dumps, with the MON
trace on so 1B's A shows for each key and 120B/117B words show what goes to and from the disc. Then make sintranx
store what SINTRAN III stores, with a test that fails first.

## M253 - 334B GetErrorMessage: a bad buffer address (ILLEGAL ADDRESS REFERENCE on SINTRAN) is not measured (open, 2026-12-27)

What the carve says: SINTRAN's GETXM (NDInsight SINTRAN/NPL-SOURCE/NPL/RP-P2-MONCALLS.NPL, SUBR GETXM; the L07
carve of 025-S3IRPIT from 107273B) checks the caller's buffer with CHLIM for 100B words from X before it does
anything else. When CHLIM refuses it, GETXM stores A 153B (ILLEGAL ADDRESS REFERENCE IN MONITOR CALL) and returns
with no skip, and nothing is written.

What ndmonlib does: from an ND-100 program, a buffer at X above 177700B (100B words would run past 177777B) stops
by name (src/handlers/mon_334B_GetErrorMessage.c; test "a buffer at 177701B that runs past 177777B stops by name"
in test/integration/test_mon_handlers.c). Any other address outside the program's area is NOT checked by the
handler, where SINTRAN may give 153B; what the front end's write does with such an address was not checked. What CHLIM counts as bad (the program's own pages, its
segments, a 1-bank or 2-bank program) is not carved.

Not built: the 153B answer itself, because no bad buffer was measured. Next: an ND-100 probe on lane 2 that calls
334B with A 56B and X at 177701B, at the first address past the program's last loaded page, and at 0, with the
buffer pre-filled with 177777B, and records the skip, A and the buffer for each; then carve CHLIM and build the
cases measured, with a test that fails first.


**2026-12-27, measured (lane 2 boot 664, row MHR-M253, MON lane high; base8, SYSTEM; MON trace lines 13173-13218):**
334B A 56B with X 177701B, with X 2000B and with X 0 each took the skip return with A D T X as loaded (A 56B);
the X 0 buffer held "NO SUCH ". So L07 does not give 153B here, as the NPL source suggested. Not measured: what it
writes at 177701B-177777B and whether it runs on past 177777B; the probe did not read those words. ndmonlib
keeps the stop by name until a probe that reads them back has run.

**2026-12-28, measured (lane 2 boot 704, probe M253B, MON lane high; base8, SYSTEM):** 334B A 56B with X 177701B,
with 177701B-177777B and words 0-77B filled with 177777B first, took the skip return with A 56B and wrote 10 words at
177701B-177712B: "NO SUCH FILE NAME'" and the tail "AM" (047117 020123 052503 044040 043111 046105 020116 040515
042447 040515). 177713B-177720B and words 0-7 kept 177777B. So CHLIM's 100B-word check did not refuse this buffer,
and SINTRAN wrote only the text's words. ndmonlib now answers it the same way. Still a stop by name: a text whose
words would run past 177777B (for example X 177777B), because what SINTRAN writes there is not measured. The 153B
answer is still not seen on L07.
## M252 - 141B DeviceControl (IOSET) has no ND-100 form; the worker's effect is in the device's output data field, not modelled (open, 2026-12-27)

What happens: an ND-100 program's 141B stops by name (no calling.nd100 form; src/handlers/mon_141B_DeviceControl.c is
the generated stub). TNCT-2039B calls it at 000147B.

Measured (lane 2 boots 478 and 488, new-planc tools/image/lane2-commands/MLA-TNCT1.cmds, debugger; ring in WSL
~/mlow-keep/b488-ring.txt, 605 instructions from the MON to its return): the list at 152B holds four parameter
addresses (625B 156B 157B 160B): DeviceNo 1, IOFlag 1, RTProgram 0, CtrlFlag 0. Real gave A 0 at P+1. The path
goes level 14 (072175B), 13 (033672B), 2 (CALLP 032201B), 4, 2, then the worker IOSET at 044021B on LEVEL 1, then 2
and back. IOSET fetches the parameters, takes the device's data fields with LOGPH (010376B), takes the output field
(053622B) for IOFlag not 0, tests bits 14 and 13 of field word 3, then runs the device's own routine through the
field (,X -3 / -4), here CTRTO 046174B. CTRTO's word offsets come from its table IDSTA 046241B (22, 16, 17, 21, 13,
15, 20): it clears bit 15 of word 22B, zeroes words 16B, 17B, 21B and 13B, and copies word 15B to 20B, all through
the T/X physical access, in the structure that the output field's words -3/-4 point at (not in the data field
itself; NDInsight tools/sintran-segment-carver/versions/L-VSX-500/re/mon-analysis/141B-DeviceControl/
IOSET-RING-2026-12-27.md). A 0 is stored for the caller (STA ,B 12). Corrected 2026-12-27: this entry first named
words 22B-40B, read from P-relative LDX constants, which was wrong.

Not built: ndmonlib has no model of those data field words, and their names are not carved. Answering A 0 without
the effect would copy the answer. Next: carve the layout of that structure (offsets 13B-22B) from the L07
symbol lists as an NDInsight note, then build only this case (device 1, IOFlag 1, CtrlFlag 0) with a test that fails
first; every other case stops by name.

## M251 - 60B: the CR LF at the first 15B after the boot is a copy of output, not the mechanism (open, 2026-12-27)

What ndmonlib does: src/handlers/mon_60B_N500M.c, case 015u, writes CR LF to the caller's terminal (put_text) on the
first 15B after the boot (cpu->started). It was built from the MRVA, MRVC and MRVD runs on lane 2
(new-planc docs/measurements/moncall-60b-104b-users-monb2-2026-12-14.md section 3), where a CR LF showed after the
probe's first 15B.

What the traces show (read 2026-12-27, MON lane low): the CR LF is not written by the 60B call. A SINTRAN program
writes it with its own MON 2B at P=061406B, device 1 (T=1), B=176200B, A=15B then 12B:
- WSL ~/laneB-keep/qmrvj/emulator.err lines 10204-10206, just before the start-up ND-500-MON-J 15B returns
  (GMON line 8578, GRET line 10208). The probe PMRVH ran on the console in between, so the CR LF landed in its
  output.
- WSL ~/mlow-keep/b484-emulator.err (boot 484, MLB-NFSP3) lines 6179-6181, just before the start-up 15B returns
  (6183), before log-in; the same code writes "> Lo..." at 7343-7355, and CR LF again at 10204-10206 and
  11272-11274, but not during NFS-PLACE-PC's 60B calls (9815, 9922).
So on real the line goes to the console (device 1) when an ND-500 event finishes, whatever terminal the caller is
on. Not known: which program owns 061406B, what event makes it write, and which terminal PC, PM and FS ran on in
boot 484.

Kept as it is: the put_text stays until the mechanism is measured and built (coordinator, 2026-12-27).
Next: lane-2 row MLB-CRLF1 (new-planc tools/image/lane2-commands/MLB-CRLF1.cmds): a stop at 061406B (level, PCR,
RTREF 004007B and the RT description), a stop at the start-up 15B's return, and LIST-RT-DESCRIPTION to name
the owner of B=176200B. Then carve that program, then build with a test that fails first.
Measured since (boots 501 and 506, WSL ~/mlow-keep/b501-dbg.txt, b506-dbg.txt): the order is the start-up 15B,
the CR at 061405B (level 1, RTREF 147421B, PCR 025606B), then the 15B's skip return, so the CR LF is written
inside the 15B. The same code then writes "> Loading Swapper" and "> Allocating memory ...", and nothing during
NFS-PLACE-PC, FS or PM. The owner is not named: 147421B read physically, through page table 0 and in the data
space is not an RT description (the symbol lists name 147421B CSTCK), and LIST-RT-DESCRIPTION ALL is ILLEGAL
PARAMETER. Next step for the owner: follow the RTREF chain word, or LIST-RT-DESCRIPTION with a program name.

## M225 - 123B ReleaseResource from an ND-100 program of its own terminal (device 37 decimal) stops by name; TPE-MON-100-B00's EXIT ends there (fixed 2026-12-27)

What happens (documentation lane, sintranx m8 md5 7373c7de, user SYSTEM, the second terminal, 37D / 45B, no
terminal type set, KERMIT and ACCOUNTS run before in the same window; its root and log are deleted): ESC, an empty
line, "(ND5000-SEMICS)TPE-MON-100-B00", HELP, RETURN ("All-commands"), RETURN (the command list, TPE>),
PROGRAM-STATUS, EXIT. EXIT stopped at P=054527B; the MON log's last record (#1261) was 123B with A=054534B, the
word there 005247B -> 000045B (device 45B, the terminal it runs on) and the next word 0. ndmonlib stops it in
src/handlers/mon_123B_ReleaseResource.c, "a bad device number or IOFlag not measured". What SINTRAN III does for a
release of the program's own terminal is not measured.

Next: a lane-2 row (MON lane low, boot 8a) with the same lines on a second terminal, MON trace on: A and the skip
after the 123B at P=054527B, and what is printed. Then build the measured answer with a test that fails first.

Measured (lane 2 boot 482, 2026-12-27, new-planc tools/image/lane2-commands/MLB-TPE2.cmds, lists read with the
debugger): TPE-MON's EXIT on terminal 47B makes two 123B. The first list is 005247B 000000B: device 47B, and the
IOFlag word is address 0, which held 7. The second list is 065471B 000001B: device 47B, IOFlag through address 1,
which held 1061B. Real gave A 0 at P+1 both times. The L07 carve of RELES (NDInsight
mon-analysis/122B-ReserveResource/RPIT-WORKER-AND-SERVER-ADM-2026-12-25.md, shared device lookup step 3) takes the
input part for IOFlag 0 and the output part for any other value.

Fix: both 123B paths in src/handlers/mon_123B_ReleaseResource.c turn the flag into the part with one helper
(reles_part), so 7 and 1061B release the output part. Test test/unit/test_calling.c "boot 482" (failed first).
Not checked: what sintranx holds at addresses 0 and 1 of TPE-MON when it runs. If the word there is 0, the call
asks for the input part of the program's own terminal, and that case was not measured on lane 2.

## M224 - a program started from its :PROG file gets RSEGM 0 in ndmonlib; what SINTRAN III leaves there is not carved, and start-up stubs that read it loop (open, 2026-12-25)

What happens: 8 programs that print nothing, and 55 rows in all, end in a 27B/33B/34B/323B loop on sintranx m8
(FILE-MAN-PRI-B00, OR-JULIE-C00, PG-JULIE-K66, UE-MEUTIL-C03 and others). The loop is the program's own start-up
stub, read in (SYSTEM)OR-JULIE-C00:PROG, bank 1, words 0-320B (MON lane high, 2026-12-25):
- 012B MON 34B, 014B MON 33B (A 240B); then it fills a 27B list in the second bank (RT program 0 = its own, buffer 26B).
- 045B MON 27B. A not 0 (connected devices): MON 0B at 047B. Otherwise U20 (RSEGM) is stored as the segment number of a
  323B list (266B-302B: SegmentNo := RSEGM, areas from words 21B-24B, which come from stub words 6 and 7, clear flag 1).
- 303B MON 323B. At 304B-320B it reads and writes the first word of each page of area 2, and EXITs to 057B.
- 057B JMP I through word 2. Word 2 is 0 in the file and the stub never writes it, so with RSEGM 0 (no segment put
  over area 1) the jump goes to 0 and the stub starts again.
The silent lane measured the same loop on lane 2 for PG-BATCH-2-K66 typed at @ (2,798 rounds in 55 s, every call P+1,
nothing printed). So 323B, 27B, 33B and 34B are not at fault: ndmonlib's 323B with SegmentNo 0 is as measured
(MONSO), and the stub reads only A and U20 of 27B's answer. The stub ends only when RSEGM names a reentrant segment
whose pages over area 1 give word 2 an entry address. The root's segment table has such segments (ORJULIE 204B from
(SYSTEM)OR-JULIE-C, LOGAD 100B, 73 pages; ORMAIEN 201B; OREDITO 202B; and others). Of the OR products, only ORDER
(segment 201B) is a reentrant subsystem in the table; OR-JULIE-C00 is not a subsystem name.

Starting by subsystem name, what is carved (NDInsight tools/sintran-segment-carver/versions/L-VSX-500/re/
command-processor/REENTRANT-START/README.md and ITEM6-PROGRAM-START-RECOVER.md):
- S3CP RECOVER 070150B-070310B: a name not starting with "(" is looked up in the reentrant table 044002B with ABLOO
  035351B; an ambiguous name gives 343B AMBIGUOUS SUBSYSTEM; no match takes the file way (070310B -> 070374B, MON 50B,
  then LAMDI 021140B at 070417B and the loader through resident 013637B / 013641B at 070454B / 070461B).
- Found: the class word 045503B + index against the user's class B-141 (070172B-070212B, 342B PROTECTED COMMAND).
- 070213B-070275B: UEFLG 145462B bits 6 and 2 cleared, 145602B bit 0 cleared, LAMDI 021140B; record word 1 177777B
  goes to 070002B (ND-500 standard domains, not read); otherwise resident 014164B with A = record word 1 (the segment).
- Resident 014164B: ACT1S := B-117 (004735B), MON 167B AttachSegment with the list at 144047B (014175B); with K 1 it
  sets 145557B from the segment table entry (014201B-014216B), 144330B := B-115 (GOTO-USER's address), 144336B bit 0,
  145462B bits 4 and 5; then 014121B (MON 4B, MON 3B, ...), not read further.
Not carved, and needed here:
- what L07's MON 167B worker stores in the RT description's RSEGM. The SINTRAN III VSX J source has it (REENT, label
  OUT: RTREF.RSEGM/177400B + segment, 12-EX-MRES-SINA.NPL), and mon_nd100_reentrant_enter does the same; L07 is not
  carved;
- what the file way does to RSEGM. Resident 014036B-014105B writes RSEGM of the current RT description (M[004007B]):
  STA ,X 21 with A 4 at 014061B, then STZ ,X 21 at 014076B, around calls to 004735B (ACT1S := 37B, then 3). It is
  reached through a pointer word in S3CP at 071427B; which command uses it is not read, and whether the file way passes
  it is not read;
- whether RSEGM is kept from one program to the next on the same terminal.

What ndmonlib and sintranx do today:
- mon_command_program (src/support/mon_command.c, reentrant_lookup) looks the typed name up in the table, in its order,
  with the same rules, and returns MON_COMMAND_START_REENTRANT; sintranx (src/run/run.c sx_session_program) then runs the
  subsystem from its segment's pages through mon_nd100_reentrant_enter (323B handler file): every segment page entered,
  RSEGM's low byte := the segment, its high byte kept.
- mon_program_load (src/support/mon_session.c, the last lines) sets RSEGM := 0 at every program start, with the comment
  "the shells' loaders load no reentrant segment with it". That rests on no carve and no measurement.

These :PROG files are subsystem parts that are never meant to be typed at @ (MON lane high, 2026-12-25, read in the
root's own install files, parity bit stripped): (SYSTEM)OR-DUMP-EN-C00:MODE gives a name only to ORDER (DUMP-PROGRAM-
REENTRANT ORDER (SYSTEM)OR-MAIN-EN-C ORMAIEN) and AD-PRODUCTION, and loads OR-EDITOR-C, OR-UTILITY-C, OR-JULIE-C,
OR-ADUTILITY-C, OR-DISPLAY-C and OR-COMMAND-C with LOAD-REENTRANT-SEGMENT, as segments only; (NOTIS)WP-100-DUMP-N:MODE
does the same for NOTIS-WP and WP-PRINT, with WP-EDITOR-N, WP-CMD-N, WP-RES-N, WP-IO-N and WP-SPOL-N as segments. A part
runs only when its main program puts the part's segment over its pages. Typed alone it loops on real SINTRAN too
(PG-BATCH-2-K66 above), so the loop is not a defect for these rows, and whether RSEGM is kept from one program to the
next does not decide them. The core lane counts 29 round-60 rows as such parts (~/ts60-work/res-r60-kinds2.json).

Still open: mon_program_load's RSEGM := 0 is not measured for a main program started from its :PROG file. Next: a
lane-2 probe that prints 27B's U20 when started at @; then, if it differs, carve L07's MON 167B worker and the file
way's RSEGM write, and build the measured answer with a test that fails first.

## M223 - 213B GetDirUserIndexes with an entered floppy directory before the colon gives 026B (open, 2026-12-25)

Measured 2026-12-25 (nd-lang probe M2DUI, MON lane low's boot 23, SYSTEM, 210518C03-SW-01D entered on FLOPPY-DISC-1
unit 0): 210518C03-SW-01D:FLOPPY-USER and the short 210518C03-SW:FLOPPY-USER the skip with T 024000B (directory
050B, user 0); 210518C03-SW-01D:QQNOUSER and 210518C03-SW-01D:SYSTEM 046B at P+1; PACK-ONE:SYSTEM T 0; FLOPPY-USER
(no directory) T 1; QQNODIR:SYSTEM 026B; :SYSTEM T 0. A user of an entered directory other than the main one now stops
by name instead of the wrong 026B: the host gives no user indexes for such a directory (Ronny's question Q99). A
directory not entered keeps 026B. Test test_nd100_243B_entered_floppy (1 check failed first).

Seen again 2026-12-26 in BACKUP-SYSTEM I05 (MON lane low's boot 237, floppy 7cde7e41 entered, word 153213B at
056454B): 213B for "PACK-ONE:SYSTEM'" took the skip with A unchanged (075513B); 213B for "210190K--01D:SYSTEM'"
gave 046B at P+1, with T X B L unchanged. ndmonlib stops by name on the second, because the host does not tell it
which users the floppy has (Q99). Not built until Ronny answers Q99.

Built 2026-12-25, the empty directory: ":SYSTEM'" (the FORTRAN-500 installer IN-FORT-XX-K02's _files_left, which
then printed "It has only 0 object entries") gave on lane 2 the skip with A 11 D 22 T 0, as "SYSTEM'" (nd-lang probe
MONFQ case q, MON lane low's boot 22). The handler now takes a colon with nothing before it as no directory (L07
carve: MUIDI 105012B in 006-S3FS calls GMUSI when the directory part is empty, NDInsight 0eb093b0). A second colon
stops by name. The floppy directory before the colon is measured by probe M2DUI (base8 boot) and stays open.

- **What happens.** BACKUP-SYSTEM-B's COPY (application lane, m7 sintranx md5 51259a3e, WSL
  ~/app-keep/bks-m7/BACKUP-SYSTEM-B-20261225-000229-T36-1.LOG #708, line 2856) asks 213B for
  "211093A00-EN-01D:FLOPPY-USER'" after ENTER-DIRECTORY ,FLOPPY-DISC-1,0 of that floppy. ndmonlib takes only PACK-ONE
  before a colon and gives 026B DIRECTORY NOT ENTERED for any other name (mon_213B_GetDirUserIndexes.c, measured only
  as NODIR:RONNY in MONFH). The program prints DIRECTORY NOT ENTERED and stops.
- **Lane 2** (NOTIS lane, NOTIS ID's first BACKUP-SYSTEM COPY with floppy 211093A--01D entered, WSL
  ~/notis-lane/l2/nida5/emulator.err): 213B from P 056455B took the skip with T 024000B at lines 98574, 98744, 102356
  and 102526 (with T 0 at 98406), and gave P+1 A 046B at 98572 and 102354 just before a skip with the same registers.
  024000B is directory index 050B (40, the floppy's index in M202's LIST-DIRECTORIES-ENTERED) in the left byte and user
  index 0 in the right byte. The names at X were not traced, so which name gave which answer, and what 046B was given
  for, is NOT VALIDATED.
- **The carve.** MCTAB[213B] in 044-S3IDPIT.bin is 105012B, page table 4, class 12B (the same table as 243B 106734B
  and 244B 107111B). In 003-S3CP 105012B is an EXIT, so the worker is in another segment on that page table; not found
  yet.
- **Not built.** Probe queued for MON lane low's boot 7: as SYSTEM, ENTER-DIRECTORY 211093A00-EN-01D,FLOPPY-DISC-1,0
  (floppy ~/notis-lane/fl/ds-a00-1/img), then 213B with "211093A00-EN-01D:FLOPPY-USER'", the short name
  "211093A00-EN:FLOPPY-USER'", "211093A00-EN-01D:QQNOUSER'" and "211093A00-EN-01D:SYSTEM'", the registers after each;
  or a debugger break at P 056455B in a lane-2 NOTIS ID run, reading the name at X on each hit. Until then the case
  answers 026B as now. If the floppy's user index comes from the floppy's own user file, ndmonlib needs that from the
  host's entered-directory record (mon_directory_find gives the index today, the users of a floppy are NOT VALIDATED).

## M222 - 44B GetUserEntry with a user name that starts with ":" stops by name; the carve reads ":SYSTEM" as "SYSTEM" (fixed 2026-12-27; an entered directory other than PACK-ONE open)

Built 2026-12-27 from the same probe (M44C cases 4 and 7, WSL ~/mlow-keep/b8a-transcript.txt lines 298-311):
`::SYSTEM` P+1 A 021B and `XX:SYSTEM` (no directory XX entered) P+1 A 026B, the buffer untouched, in
src/handlers/mon_44B_GetUserEntry.c (the directory part goes to mon_directory_find, GDIRI). Which routine refuses
`::` (GMUSI or a second FLPAR) is not read in the carve. A directory before the ":" that is entered and is not
PACK-ONE is not measured and still stops by name.

Measured and built for a single leading ":" (2026-12-25): nd-lang probe M44C on lane 2 (MON lane low's boot 8a, as
SYSTEM, plain pack) gave `:SYSTEM'` SYSTEM's entry with the skip, the same words as `SYSTEM'`; `:` alone 045B;
`:NOSUCH` 047B; `PACK-ONE:SYSTEM` the entry. `user_match` now drops one leading ":" (test_sessions, the 44B M44C
checks). Still open, and stopping by name: `::SYSTEM` (lane 2: 021B) and `XX:SYSTEM` (lane 2: 026B), a directory
name that is not PACK-ONE.

The NOTIS ID install (IN-DS-ID-EN-A00 on sintranx, NOTIS lane, WSL
`~/notis-lane/sx/sid7/monlog/IN-DS-ID-EN-A00-20261224-233855-T1-4.LOG` line 7347, call #522, back to 103216B) gives
44B the name `:SYSTEM'`. `user_match` in `src/support/mon_config.c` takes any ":" as a directory before the user
and stops with "a user name with another directory than PACK-ONE before it". On lane 2 every 44B from P=103216B took
the skip with the registers unchanged (`~/notis-lane/l2/nida5/emulator.err` lines 136586-136827). Lane 2's name text is
not traced, so that lane 2 was given `:SYSTEM` too is NOT VALIDATED; MON lane low's boot 5 reads it at 103216B.

What the L07 carve says (NDInsight `tools/sintran-segment-carver/versions/L-VSX-500/re/segments-ref/006-S3FS/006-S3FS.asm`,
symbols `../../006-S3FS.ghidra-symbols.txt`; the calls of MRUSE are listed in
`re/mon-analysis/44B-GetUserEntry/CARVE-2026-12-21-MRUSE.md`):
- MRUSE copies the name in (USCPS) and calls FLPAR 046231B with A = DUSEN 043334B (105104B). DUSEN holds the text
  "SUUSER NAME: '" (051525B 052523B 042522B 020116B 040515B 042472B 020047B): FLPAR's two kind letters are S and U.
- FLPAR's character check (046430B-046534B): letters, digits, "-" and "'" pass for every kind; kind A turns away
  anything else (046456B); ":" then passes (046462B-046465B) before kind U turns away "(", ")", ";", '"' and "."
  (046466B). So a ":" is a legal character in a user name.
- MRUSE then calls SEPST 042237B (105122B, link cell 105254B). SEPST scans for the first ":" (042253B-042271B).
  - With one, it copies the characters before it into its output (042300B-042327B) and counts past the ":".
  - Without one, its output is the apostrophe alone (042343B-042346B).
  - So `:SYSTEM'` and `SYSTEM'` both give an empty directory part, and the user part starts after the ":" or at the
    start.
- MRUSE reads the first character of the directory part (GETCH, 105127B). If it is the apostrophe, it calls GMUSI
  054527B (105135B). Otherwise it calls GDIRI 047402B, the directory lookup, and then GUSEI 053740B. `:SYSTEM'` takes
  the GMUSI way, the same as `SYSTEM'`.
- Not read through: what GMUSI looks the user up in (the main directory or the caller's default directory). Both
  forms reach the same call, so the answer is the same for both either way.

To do: once boot 5 has shown what lane 2's program gives at 103216B, a test that fails first, then let `user_match`
take a leading ":" with nothing before it as no directory. Every other text before a ":" keeps today's rule.

## M221 - LIST-FILES through 317B stops by name; COPY-FILE onto another user's file with write access measured at @, the 317B return open (fixed, 2026-12-26)

Two 317B stops from the application lane on sintranx (WSL ~/m5-sxpin, md5 35aa78d5). Neither has been run on lane 2.

LIST-FILES: in CONVERT-DOM-A03 (an ND-500 program, run as DOMAIN-USER), "@LIST-FILES LINKAGE-LOAD-H02,," typed
at its CONV: prompt (call #242) stops with "the command LIST-FILES is not built through 317B" (mon_command.c, the
317B door: only commands with a measured 317B form are carried out). That is the right answer until LIST-FILES
through 317B is measured: its output, the return (normal or skip) and A afterwards. The line was typed by hand,
not part of a real job, so it stays a named stop. Evidence: WSL ~/app-keep/cvd3-m5.

COPY-FILE: INSTALL-ADA-A00 as SYSTEM, after "Checking ADA-COMMON is correctly set up", gives through 317B
"COPY-FILE (ADA-COMMON)ADA-INST-DD-A00:PROG (10745A00-XX-01D:FLOPPY-USER)ADA-INST" (P=054713). The installer
made the destination file before the copy. copy_destination in mon_file_table.c stops: "COPY-FILE to another
user's file that is there, with write access (not measured)". The case without write access is measured (NOT
WRITE ACCESS). This blocks the Ada install on sintranx. MON lane low measures it in its boot 1: at @ and through 317B
with a probe made from new-planc tools/image/nd100-probes/CFADA.MAC, then the file read back. It gets built from that.
Evidence: WSL ~/app-keep/ada-inst3-m5 (run.txt, log line 10291).

Lane 2, MON lane low's boot 1, 2026-12-24 (as SYSTEM, WSL ~/mlow-b1/run/transcript.txt lines 520-600, disk kept in
~/mlow-b1/run/ND5000.IMG):
- CREATE-USER ADA-COMMON and GIVE-USER-SPACE ADA-COMMON,1000 printed nothing.
- "CREATE-FILE (ADA-COMMON)ADA-INST-DD-A00:PROG,," printed an empty line, then NOT DIRECTORY ACCESS (tried three times).
- So the destination never existed. "COPY-FILE (ADA-COMMON)ADA-INST-DD-A00:PROG (SYSTEM)ADASRC:PROG" printed an empty
  line, the name in quotes, then NO SUCH FILE NAME, at @. Through 317B (probe CFADG) it printed the same, and came back
  on P+1 with A 17B, D 1, T 2, X 3.
So the copy onto a file that is there could not be set up, because SYSTEM may not make a file in ADA-COMMON.
Correction, 2026-12-24, MON lane high: sintranx was not different. The installer switches user first. In
~/app-keep/ada-inst3-m5's log:
- #1679: 241B NewUser to ADA-COMMON. So #1796 "CREATE-FILE (ADA-COMMON)ADA-INST-DD-A00:PROG,," is made by ADA-COMMON,
  in its own folder.
- #1815: SET-FILE-ACCESS of that file RWACD,RWACD,RWACD, still as ADA-COMMON.
- #1829 and #1833: 242B OldUser, then 241B NewUser back to SYSTEM.
- #1850: the COPY-FILE as SYSTEM, onto ADA-COMMON's file that is there and open to everyone.
Boot 1 typed the CREATE-FILE as SYSTEM, so its refusal is right, but it is not the installer's case. ndmonlib answers
both of boot 1's cases as lane 2 did, from an ND-100 program (test_mon_handlers.c, the QZADA block): the refusal, and the
COPY-FILE onto a file that is not there (the name in quotes, then NO SUCH FILE NAME). The open case is still the original
one: COPY-FILE by SYSTEM onto another user's file that is there and open to it. The application lane measures it on lane 2:
create and SET-FILE-ACCESS as ADA-COMMON, then COPY-FILE as SYSTEM.
Measured at @ on lane 2 by the application lane, 2026-12-24 (copy of ND5000.IMG md5 7fa5fbba; WSL ~/app-keep/l2cf,
transcript.txt lines 54-125, checked by MON lane high):
- As SYSTEM: CREATE-USER ADA-COMMON, GIVE-USER-SPACE ADA-COMMON,1000. As ADA-COMMON: CREATE-FILE
  ADA-INST-DD-A00:PROG,, and SET-FILE-ACCESS ADA-INST-DD-A00:PROG,RWACD,RWACD,RWACD (the installer's #1796 and #1815).
- As SYSTEM: "COPY-FILE (ADA-COMMON)ADA-INST-DD-A00:PROG (SYSTEM)ADASRC:PROG" printed no message, at @.
- FILE-STATISTICS after it: still (PACK-ONE:ADA-COMMON)ADA-INST-DD-A00:PROG;1, INDEXED FILE, public, friend and own
  access READ, WRITE, APPEND, COMMON, DIRECTORY (the access set before the copy is kept), OPENED 1 TIME, 108 PAGES,
  219856 BYTES.
- The file read off the pack with ndtool: 219856 bytes, md5 62d9d691a9e272735c0ed9586f57cd8e, the same bytes as
  ADASRC:PROG.
So SYSTEM may copy onto another user's file that is there and open to it; the destination keeps its owner, its name
and its access, and gets the source's bytes. Still not measured: the same copy through 317B, that is the return
(P+1 or skip) and A, D, T, X afterwards. Boot 1's CFADG gave those only for the failing case. copy_destination keeps
the stop until a 317B run of this case is measured. It is a boot-4 or boot-5 item for MON lane low: CFADG's steps
on this set-up.
Through 317B, MON lane low's boot 4, 2026-12-24 (lane 2, WSL ~/mlow-b4/run/transcript.txt lines 354-431, checked
by MON lane high). As SYSTEM: COPY-FILE "ADASRC:PROG" PMRVA:PROG, CREATE-USER ADA-COMMON, GIVE-USER-SPACE
ADA-COMMON,1000. As ADA-COMMON: CREATE-FILE ADA-INST-DD-A00:PROG,, and SET-FILE-ACCESS ...,RWACD,RWACD,RWACD.
FILE-STATISTICS then gave OPENED 0 TIMES, 0 PAGES, 0 BYTES. As SYSTEM: probe CFADG (A the text, D 1, T 2, X 3).
- 317B came back on P+1 with A 17B (the text address), D 1, T 2 and X 3, as loaded. Nothing was printed.
- FILE-STATISTICS after: still (PACK-ONE:ADA-COMMON)ADA-INST-DD-A00:PROG;1, INDEXED FILE, the same access for all
  three, OPENED 1 TIME, OPENED FOR WRITE, 1 PAGE, 2048 BYTES (the source here was PMRVA:PROG).
Built (test_mon_handlers.c, the QZADA block, failed first on the stop): copy_destination lets the copy onto another
user's file with write access go ahead, the return as above. Left open in this entry: LIST-FILES through 317B.

LIST-FILES through 317B, measured on lane 2 (MON lane low's boot 143, 2026-12-26, nd-lang probe
nd500-probes/M317L.PLNC, SYSTEM; WSL ~/mlow-keep/b143-transcript.txt): "LIST-FILES M317L,," printed
"FILE 132 : (PACK-ONE:SYSTEM)M317L:DOM;1" and gave the normal return, ERRCODE 0; "LIST-FILES ZQNONE,," (no file
fits) printed nothing, the normal return, ERRCODE 0. Built (test_command_files.c, M317L cases, failed first on the
stop): LIST-FILES has the 317B door and takes "NAME,," as from an ND-100 program; any other form through 317B
(an output file) stops by name, not measured.

## M220 - RT-LOADER DUMP-SEGFILE-BITMAP is not built; the NOTIS DS batch job ends there (open, 2026-12-24)

sintranx S126: the NOTIS DS install's batch job gives DUMP-SEGFILE-BITMAP to RT-LOADER, which on sintranx is this
library's loader (`src/support/mon_rt_loader.c`). The name is in its command list but the command is not carried
out: it stops by name ("RT-LOADER: the command DUMP-SEGFILE-BITMAP is not built"), and the job ends early.
What the manual says (ND-60.051.08, SINTRAN III Real Time Loader, page 32; read by the core lane, NOT measured):
it asks SEGMENT FILE NO.: and OUTPUT FILE:, prints the segment file's page bit map as rows of eight octal words,
each row led by its word offset in octal (0, 200, 400 ...), one bit a page (1 used, 0 free), and ends with three
lines: NUMBER OF PAGES IN SEGMENT FILE:, FREE PAGES ON SEGMENT FILE: and NUMBER OF CONTINUOUS FREE PAGES:. With no
segment file number it dumps all four segment files.
Not known, so not built: where RT-LOADER reads the bit map from (the instruction lane is carving the RT-LOADER
program; its source is not in NDInsight's NPL tree), the exact bytes and spacing it prints, and how the bit map
maps to this library's segment file model (which pages ndmonlib counts as used). Needed: that carve, and a lane-2
run of DUMP-SEGFILE-BITMAP (no number, 0, and the NOTIS DS job's own form) with the printed text read back byte for
byte. Until then it stops by name.
- 2026-12-24 (MON lane low): segment files 3 and 4 built, the form "DUMP-SEGFILE-BITMAP n,TERMINAL" only, as lane 2
  answered in MON lane low's boot 2 (nd-lang tools/image/lane2-commands/MLB2.cmds, as SYSTEM after a fresh log-in;
  session log in WSL ~/mlow-b2/run): 3 gives CR LF CR LF "SEGMENT FILE NO.   3 NOT DEFINED" CR LF CR LF and the
  prompt (that pack has files 0, 1 and 2; sintranx has no file 3 either); 4 gives CR LF "PARAMETER NO.  1 IS
  ILLEGAL" CR LF and the prompt. Files 0 to 2 and every other form still stop by name: what sintranx prints for
  them is the plan page's question 70. Boot 1 showed RT-LOADER needs the scratch file open: with 100B closed by a
  program it answered "NO SCRATCH FILE OPENED WITH FILE NO. 100" and left (not built). Test: test_rt_loader
  segfile_bitmap_3_4 (failed before the code).

## M219 - 216B, 251B, 252B and 272B have no ND-100 form; the NOTIS ID install makes all four (open, 2026-12-24)

Built 2026-12-25, 251B's ND-100 form for the measured case (nd-lang probe CPDLB, MON lane low's boot 23, WSL
~/mlow-keep/b23-*; carve COPAG, NDInsight 391aa710): T the source, A the destination, D a buffer, X the address of
the first page. From page 0 of a 3-page source: P+2 with A 3 (the source ran out of pages), T 0, X 3 (the page after
the last one copied), D as loaded, and all 3 pages in the destination. Test test_nd100_251B_copy_page (3 checks
failed first). Still stopped by name: the P+1 and P+3 returns, a first page past the end, a number that is no open
file. The buffer at D (MON lane low's boot 28, probe CPDLX, CPDLB linked fresh, WSL ~/mlow-keep/b28-dump272.bin):
filled with 031463B before 251B, it held 031463B in all 1024 words at the next MON, in I and D space, so 251B
leaves it as it was and ndmonlib writes nothing there (test test_nd100_251B_copy_page; it fails with a wrong
expected value). That part is closed; 216B, 252B and 272B below stay open. 272B: lane 2 deleted page 1 (blocks 4-7) out of the middle
of ZQDSB (skip, A 0, D 1 the pages deleted; the blocks then read 022B, the rest kept, FILE-STATISTICS 2 pages, 0
bytes). A page missing in the middle of a file has no place in ndmonlib's flat host files: Ronny's question Q100, not
built. The ND-500 entries of 251B and 272B answered a made-up error -1; they now stop by name (1 check failed first).

Lane 2's call list for the NOTIS ID install after today's stop point (nd-lang bbd92f9fe,
docs/measurements/notis-lane-calls-2026-12-24/id-program-calls.txt) holds 7 SetObjectEntry (216B), 19 CopyPage (251B),
14 BackupClose (252B) and 12 DeletePage (272B). ndmonlib has no ND-100 calling form for any of them
(mon_calling_gen.h), so sintranx stops by name at the first (mon_nd100_no_form). The registers at the call agree with
the manual's MAC examples (the YAMLs' examples):
- 216B: A 122171B (the buffer), D 121747B (the remote id, used only with X bit 15), T 0 and 12B (directory index in
  the left byte, user index in the right), X 160B-163B (object index);
- 251B: T 105B (source file), A 106B (destination file), D 0 and 200B (the buffer), X 075723B (the double word with
  the page);
- 252B: T 105B and 106B (file number), A 0 (the flag);
- 272B: T 106B (file number), A and X both 075704B (the first and the last page: the same double word).
Not buildable from this list: it has no return for any of them, nor for other calls that wait (50B: 167 calls, 7
returns; 317B: 44 calls, 3 returns; 241B and 242B: 75 calls, none), so how they return, what is in the registers after,
and the two error returns of 251B are not measured. The carves (NDInsight re/mon-analysis/216B-SetObjectEntry,
251B-CopyPage, 252B-BackupClose, 272B-DeletePage) hold the workers (DWOBJ 104410B, COPAG 110050B, BCLOS 103350B, DELPG
110472B in 006-S3FS); the link from the call to each worker is not carved. Needed: a lane-2 run of ID that records
the return of each of these (ND100X_GUEST_MON_DUMP of one call per run, or a probe per call), and what the files look
like after (dates, version, pages), then the forms built test-first.

The link from the call to the worker, 2026-12-24 (MON lane high): MCTAB at 005620B, byte-read from NDInsight
tools/sintran-segment-carver/versions/L-VSX-500/segments/044-S3IDPIT.bin (load base 4000B), after checking known slots
(5B 102021B RDISK, 124B 037076B PRSRV, 144B 026354B MAGTP, 200B 0). MCTAB[216B] = 104410B DWOBJ, [251B] = 110050B
COPAG, [252B] = 103350B BCLOS, [272B] = 110472B DELPG, the FILSYS-SYMBOLS names in 006-S3FS. BCLOS is the first entry
of the close routine that 43B (MCTAB[43B] = 103355B, CLOFI) and 236B (MCTAB[236B] = 103353B, SPERM, which calls SETPO
072465B) also enter; BCLOS clears status bit SSM and sets SSK, then goes to the same body at 103357B. DELPG's early exits,
read in 006-S3FS (all go to the exit through 110614B with the error number in A):
- 110501B calls LOGPH (010376B, the file number to its open-file entry); X := D, the entry address. When it is 0:
  132B (NO FILE OPEN WITH THIS NUMBER) if LOGPH gave A = 0, 125B (NOT OPEN FOR RANDOM WRITE) if not (110504B-110511B).
  What LOGPH's A stands for is not read;
- entry word 3 bit 14 clear: 133B (NOT MASS STORAGE FILE, 110513B-110516B);
- entry word 3 bit 15 set: 125B (110520B-110522B);
- two calls through 110616B read the first and the last page double words (X = list words 2 and 0, 110524B-110537B);
  their error goes out unchanged;
- entry word 5 equal to 6: 174B (ILLEGAL PARAMETER, 110540B-110546B); what 6 stands for is not read;
- last page minus first page negative (32 bits, 110570B-110604B): 174B.
The texts are ndmonlib's error table (mon_error_text.c). Which bits of the entry ndmonlib keeps for these, and what
lane 2 answers, is for the probe run.
The returns, lane 2, 2026-12-24 (MON lane high): the NOTIS ID install run again with ND100X_GUEST_MON_TRACE=1 (WSL
~/mh8-id/emulator.err, kept; the disk after the run in ~/mh8-id/ND5000.IMG). Every return traced is the skip return:
- 216B: 7 calls, 7 returns; A, D, T and X come back as they went in;
- 251B: 19 calls, 7 returns traced; each gives A = 3, T = 0 and X = D + 4 or D + 3 (D 0: X 30B; D 300B: X 304B
  once, 303B after). The 12 untraced ones are each followed straight away by 272B; why the trace drops them is not
  read. What A = 3 means is not read (in ndmonlib's table 3 is END OF FILE: NOT VALIDATED for 251B);
- 252B: 14 calls, 14 returns; A = 0, the rest unchanged;
- 272B: 12 calls, 12 returns; A = 0, D = 0, T and X unchanged.
The order per file: 251B (D 0), then 251B with D 100B, 200B, 300B each followed by 272B (D 77B, 177B, 277B), then
252B, 216B (X one higher each file), 252B. Still to read: COPAG's code for A and X after the call, and the files on
the disk after the install. No form is built yet.
How 251B returns, carved 2026-12-24 (MON lane high; L07 006-S3FS COPAG, checked against the manual's MAC example in
251B_CopyPage.yaml). There are three returns, and the saved P is word 4 of the call's working field (,B 4):
- P+1: an error on the destination. 110424 stores A (the error) and goes to 110355, which leaves P as it is;
- P+2: an error on the source, end of file included. 110127 sets A = 3 when the page is past the file's end (file entry
  word 23 against the page). 110376 sees A = 3 and goes 110402-110423, which puts the double word ,B 16 into T and X.
  It enters 110354, so P goes up by one. This is the "skip A = 3" the trace showed, with T 0 and X 30B, 304B or 303B;
- P+3: the normal return. 110350 stores A and D (the first missing page) and enters 110353, so P goes up by two. T and X
  get the last missing page (110341-110346).
GUESS, NOT VALIDATED: the 12 untraced 251B calls came back on P+3, which the trace does not look for (it catches only P+1 and
P+2). Also NOT VALIDATED: the A, D, T and X values on the P+3 return, and what the copy does to the destination file.
216B, 252B and 272B are stubs with no work part (mon_set_error -1). So the forms need a probe run that shows what
each call does to a file, not only how it returns.
The P+3 return cannot be given today (read 2026-12-24, MON lane high): MonNd100.skip (include/ndmon/mon_calling.h) is 1
for P+2 and nothing else, and nd100x applies it as one step (src/ndmon/nd100x_ndmon.c, `if (c.skip == 1) gPC++`). So 251B's
normal return needs a change to the interface between ndmonlib and nd100x. That is Ronny's to decide (plan question), and
251B stays a stop by name until then. 252B and 272B return at P+1 or P+2, which the interface has.
Lane 2, MON lane low's boot 3, 2026-12-24: probe CPDLA (new-planc tools/image/nd100-probes/CPDLA.MAC) as SYSTEM on
terminal 1. Raw output in WSL ~/mlow-b3/run/session.log, read by MON lane high. Each line is the case, the return, then
A D T X at the return:
- 01 50B "ZQSRC":DATA new, access 2: skip, 101B 3777B 2 100B; then 120B blocks 0-13B with no failing write.
  02 50B "ZQDST":DATA new, access 2: skip, 102B 3777B 2 105B.
- 03-06 251B, T 101B (source), A 102B (destination), D -1, X the address of a double word holding page 0, 1, 2 and
  then 3: all four came back on P+2 with A 3, D -1, T 0, X 3. By the carve above, P+2 is an error on the source and
  A 3 is "page past the end", with T X the double word ,B 16. Here that is 0,3, the source's page count. Page 0 to 2 were
  not past the end, so why those three got the same answer is NOT VALIDATED. Two possible reasons, neither read: the
  source was opened with access 2 (write), not for read, or D -1 as the buffer. No P+3 return was seen.
- 07 272B, T 102B, A and X the address of one double word holding 1: skip, A 0, D 1, T 102B, X 76B.
- 10 252B, T 102B, A 0: skip, A 0, D 1, T 102B, X 76B. 11 252B, T 101B, A 1: skip, A 1, D 1, T 101B, X 76B. LIST-OPEN-FILES
  afterwards shows only 100B (the scratch file), so both 252B calls closed their file. A comes back as it went in (0 and 1).
  Whether D 1 and X 76B are values from before the call is NOT VALIDATED: CPDLA does not print them before the call.
- FILE-STATISTICS: ZQSRC 3 pages, 6144 bytes, OPENED 1 TIME; ZQDST 2 pages, 0 bytes, OPENED 1 TIME. Both have public R,
  friend RWA, own RWAD.
  The pages of ZQDST were not dumped. So what 272B removed, and why a file with no copy holds 2 pages, are not
  measured.
216B's worker DWOBJ, carved 2026-12-25 (MON lane high; L07 006-S3FS 104410B-105010B, MCTAB[216B] 104410B). The word
offsets below are relative to the two areas the code works on: ,B 124 (the file's entry as SINTRAN holds it) and ,B 125
(the caller's 32 words). How those offsets map to the words of the object entry in the manual is NOT VALIDATED.
- T (,B 1) is checked first. The directory index in the left byte and the user index in the right byte are compared
  with constants (104426B-104445B). When they do not match, bit 6 of a word decides the rest (104451B). The meaning of
  either branch is not read.
- Errors, each to the error exit 104764B:
  - 070B NOT DIRECTORY ACCESS (104501B, 104507B, 104613B);
  - 247B OBJECT ENTRY NOT USED, when bit 15 of the entry's word 26 is clear (104625B-104631B: BSKP ZRO 170 skips the
    jump past the error when the bit is 0);
  - 105B FILE ALREADY OPEN, when the entry's word 50 is not 0 (104632B-104635B);
  - 056B NO SUCH FILE NAME, when the name in the caller's words is not the entry's name (104766B). Two loops
    (104645B-104663B and 104673B-104711B) compare the two areas byte by byte up to an apostrophe (047B). So 216B cannot
    rename a file.
- What it writes into the entry (104712B-104753B). Words 43 and 45 are copied from the caller. Then 7 words are copied
  from offset 23 (through 105002B), and the double word at 62. Word 26 keeps its own bits except bit 13, which comes from
  the caller (masks 157777B and 020000B at 105003B-105004B). Bit 12 of word 26 is then cleared when the caller's bit 12
  is 0. Everything else in the entry stays as it was.
- Then the routine through 105005B runs, and MIN ,B 4 (104760B) gives the skip return. This fits the 7 measured skips
  with A D T X unchanged.
- Not built. Probe queued for boot 7: in the ID install on lane 2, read the 32 words at A before each 216B, and the
  file's object entry with 215B (GetObjectEntry) before and after the call. That shows which fields of the entry each
  copied offset is. Also a probe that changes a name in the words, which by the carve gives 056B.
Offsets mapped onto the object entry, 2026-12-25 (MON lane high). ,B 133 is B + 62B (104532B-104534B, the constant
062B at 104575B), where the caller's 40B words are copied (SAT 40, 104536B). ,B 125 is ,B 133 - 26B (104622B-104624B, the
constant 026B at 104772B). The entry's own area at ,B 124 is used with the same offsets. So DWOBJ offset n is word
n - 26B of the 64-byte entry. With NDInsight SINTRAN/Filesystem/on-disk-format/object-entry.md (its byte offsets checked
on a real pack):
- 26 is word 0, bytes 0-1, the header. Bit 15 is "in use", so 247B is given for an entry not in use. Bits 13 and 12 are
  the ones the call may change; what they mean is in that page's section 4.1 (not read here).
- 27 and 37 are where the two name loops start (byte offsets 2 x 27B and 2 x 37B, 104636B-104642B and 104664B-104670B),
  words 1 and 11B. These are the name (bytes 2-17) and the type (bytes 18-21). Both must equal the file's own, or 056B.
- 43 is word 15B, bytes 26-27, the access bits.
- 45 is word 17B, bytes 30-31, which that page calls the device number (INFERRED there).
- 50 is word 22B, bytes 36-37, current_open_count. It must be 0, or 105B FILE ALREADY OPEN. This fits measured 215B
  (MPEG: word 18 is 1 while the file is open).
- 23, 7 words to 51, are words 23B-31B, bytes 38-51: total_open_count and the three dates, created, last read and last
  write.
- 62, a double word, is words 34B-35B, bytes 56-59, the byte count minus 1.
So 216B changes the access bits, the device word, the open count, the dates, the byte count and two header bits. It
keeps the name, type, versions, file-type flags, reserving user, owner, page count and file pointer. This mapping is
read from the code and the on-disk page; the boot-7 probe M2SOE checks it word by word.
Enough for 252B's return (skip, A unchanged, the file closed), but not for what it writes to the file. It is not built
from this alone. Needed next (boot 4 or 5): CPDLA again with the source opened for read, D a real buffer address, D and X
printed before each call, and ZQDST's pages read back after 251B and again after 272B.
What A = 3 is, carved 2026-12-24 (MON lane high; L07 006-S3FS COPAG 110050B-110440B, read with the manual's text in
metadata/calls/251B_CopyPage.yaml):
- COPAG is a loop over pages. The page asked for is fetched into the double word ,B 16 (110101B). Each pass checks the
  source (110110B-110154B), moves one page (110157B, through the pointer at 110215B), adds one to ,B 16 (110321B-110323B,
  MIN ,B 17 and the carry into ,B 16) and goes back to the checks (110324B, JMP 110134B).
- The source check at 110120B-110130B takes the source's open-file entry words 23B-24B and subtracts the page in ,B 16
  (32 bits). If the result is negative it sets A = 3 and leaves for the error exit (110211B -> 110376B). There A = 3
  takes the P+2 path (110376B-110423B): ,B 16, the page that failed, goes to the call's T and X (,B 1 and ,B 0), and P
  goes up by one (110354B).
- The manual's text gives the same meaning: "ErrorCode in W1 register (3 if end-of-file)" for the source error return.
So A = 3 on P+2 is END OF FILE on the source: the copy went from the page asked for up to the source's end, and T X
are the first page past it. This fits all four boot-3 returns: the source has pages 0-2, so every start (0, 1, 2 or
3) ends with T 0, X 3. D stays as it went in (-1). Words 23B-24B of the entry are named OFPAG in the K03 and K05
FILSYS-SYMBOLS (no L07 copy of that list is in NDInsight). That they hold the last page of the file in L07 is
NOT VALIDATED. They fit the measured values only if they hold 2 for a 3-page file.
What this changes:
- On a disc file with no holes, every 251B ends this way, at P+2 with A = 3, unless an error comes first. The P+3 normal
  return comes only with a missing page, and the manual says that happens only when the source is a directory. So the
  earlier GUESS that the 12 untraced 251B calls of the ID install came back on P+3 is most likely wrong. Why the trace
  missed them is still not read. Q72 (three returns) then blocks only the directory and missing-page case, not the
  install's copies. NOT VALIDATED until a run shows the ID calls' returns.
- Pages 0 to 2 were copied in boot 3 by this reading, so ZQDST should have had pages 0-2 before the 272B of page 1.
  That would explain its 2 pages afterwards. NOT VALIDATED: the destination's pages were not read, and which destination
  page each source page goes to is not read.
Not built yet. Two things are measured: the return, and that nothing is copied when the first page is already past the
end (carve: the check at 110120B comes before the first move at 110157B). What the copy writes into the destination is
not measured, and a form for it would put error results in T and X on the P+2 return. None of the generator's return
forms (tools/gen_mon_calling.py) does that. It is built once CPDLB (asked of MON lane low for boot 4 or 5) shows the
destination's pages.
Built 2026-12-25, 252B's ND-100 form (MON lane high; NDInsight 181101db): T the file, A the flag. A file that is open
is closed with 43B's close of one file, and the call skips with A and T as loaded. This was measured on lane 2 with
CPDLA (boot 3, cases 10 and 11: A 0 and A 1, then LIST-OPEN-FILES without either file) and M252C (boot 35, case 04).
ndmonlib's close writes no date and no version, which is what the manual asks of 252B. After 252B and after 43B the
object entries (274B and 215B) were the same but for their last word: 043133B after 252B, 043135B after 43B. What that
word is, and so what 252B leaves out, is not read. D and X after the call: no probe printed them before it, and ndmonlib
leaves them as loaded (NOT VALIDATED). Still stopped by name: a number that is no open file, -1 and -2, and the ND-500
entry. Test test_nd100_252B_backup_close (3 of 4 checks failed first; the stop by name held already).
272B, lane 2, MON lane low's boot 40 (probe M272D, WSL ~/mlow-keep/b40-transcript.txt): the last page of a 3-page file
(page 2 of pages 0-2) skips with A 0, D 1 (the pages deleted), T and X as loaded. Blocks 0-7 then read as written and
10B-13B read 022B. FILE-STATISTICS gives 2 PAGES, 6144 BYTES: the byte count is not lowered. A number that is no open file
gave 132B at P+1, and a last page before the first gave 174B at P+1, both as carved in DELPG. The middle page (cases
05-06, for Q100) skipped with D 1, blocks 4-7 read 022B and the rest was kept. This is buildable without Q100 and not
built yet.
216B, lane 2, boot 41 (probe M2SOE, WSL ~/mlow-keep/b41-transcript.txt): with one word of the entry raised by one, every
216B (words 0 and 13B-37B) skipped with A 550B, D 3777B, T 0, X 207B (the object). Read back with 215B, only words 15B,
17B, 23B-31B, 34B and 35B had changed, so those are the words 216B writes. 34B and 35B read back 0, and whether the old
value was 177777B is not read. A changed name gave 056B at P+1, as the carve's name compare (104645B-104663B) says. The
case with the file open did not reach 216B's 105B: the 50B open itself gave 076B. After the run FILE-STATISTICS of ZQOE
shows an empty type line, a broken open date, 0 pages and 1 byte, so the probe's own writes damaged the entry. Which
field each word is, and the open-file case (word 50B tested at 104632B), are still to read and measure.
Built 2026-12-25, 272B's ND-100 form (MON lane high; NDInsight 899f25ee): T the file, A and X the addresses of the first
and the last page as double words. The measured error exits are built: a number that is no open file gives 132B at
P+1 (M272D 03), and a last page before the first 174B at P+1 (M272D 04). The delete itself stops by name, the last page
too. After it SINTRAN keeps the byte count (6144 BYTES with 2 PAGES), but ndmonlib takes the byte count from the host
file's size at every open and close, so a file whose bytes reach past its pages cannot be kept. Building it needs a
byte count kept apart from the host size (in the side file, say), read by every place that now takes the size; that
is a change to the file model, and it is the same need as Q100's page missing in the middle. Test
test_nd100_272B_delete_page (the two error exits failed first).
Built 2026-12-25, 216B's ND-100 form (MON lane high; NDInsight 27f0b990): A the entry (40B words as 215B gives it),
T the directory and user index, X the object index. DWOBJ read in full for what it takes (104632B-104753B): the name
and the type compared, each up to its apostrophe (056B); the current opens (word 22B) not 0: 105B; then word 15B
(access), word 17B, the 7 words 23B-31B (times opened and the three dates), the double word 34B-35B (bytes less one),
and of word 0 bit 020000B, with the caller's bit 010000B clearing that bit (mask 157777B). That matches boot 41
word for word. ndmonlib writes the access (rights word) and the open count and dates (side file), as SYSTEM, on a
closed file (mon_file_set_object_entry_at). It stops by name, writing nothing, on what it cannot keep: word 17B,
the bytes (the host file's size, as for 272B), header bit 020000B, and a modified bit other than its last write date
gives. That last one is measured: in boot 41 a last write date written onto a never-written file left word 0 as it
was, while ndmonlib takes the bit from the date. Also stopped by name: a caller other than SYSTEM, a directory other
than 0, an index past 377B or with no file, a remote file, and the ND-500 entry. 105B is carved, not measured. Tests
in test_command_line set_object_entry (the dispatch check failed first, and the file-layer checks did not link
before the code).
## M218 - 323B reads ClearFlag (the sixth word of the list) and never uses it (open, 2026-12-24)

SPLRE's OVFI step (RP-P2-SEGADM.NPL 071210B, L07 carve 071210B-071226B: LDA ,B 25; JAZ) runs when the sixth
parameter is not 0: it writes the background segment number (CBSGNO) into every word of the program's page-owner
table entry (POT, 200B words from CPOTADDR), before the new areas are set up. ndmonlib's generated fetch reads
ClearFlag (mon_calling_gen.h) and mon_323B_SegmentOverlay.c never looks at it, so a 323B with it set does the same as
one without. Both values are in measured cases (probe MONSY case 5 with 0; the reentrant subsystems' first call and
PLANC-100's (0, 0, 100B, 104B, 23B, 1) with 1), but no probe compared the two on the same pages, so what clearing the
entry changes for the program (GUESS, NOT VALIDATED: a page the program has its own copy of is no longer kept when
its segment comes back) is not known. Not stopped by name, because PLANC-100 and the subsystems give 1 on every run.
Needed: a lane-2 probe, MONSY case 5 again with ClearFlag 1 (a write into a page under segment A, segment B over
other pages, A again over the same pages), then the rule built from it with a test that fails first.

## M217 - CREATE-FRIEND, SET-FRIEND-ACCESS and CLEAR-DEFAULT-DIRECTORY had no door for an ND-100 program (fixed 2026-12-24, parts open)

The NOTIS DS install (DS-XCOM, 317B texts 24, 25 and 36; nd-lang docs/measurements/notis-lane-calls-2026-12-24/
ds-317-texts.txt) gives "CREATE-FRIEND SYSTEM", "SET-FRIEND-ACCESS SYSTEM RWACD" and "CLEAR-DEFAULT-DIRECTORY
210691C02-EN-01D"; ndmonlib had the two friend commands at the @ prompt only and no CLEAR-DEFAULT-DIRECTORY at all.
Lane 2 (the NOTIS lane, run nfr1, typed at @ as SYSTEM, nd-lang 98aedd34e): CREATE-FRIEND SYSTEM as SYSTEM
ATTEMPT TO CREATE YOURSELF AS FRIEND, SET-FRIEND-ACCESS SYSTEM RWACD NO SUCH FRIEND, CREATE-FRIEND NOTIS nothing and
a friend with READ, an unknown user NO SUCH USER NAME IN MAIN DIRECTORY / NO SUCH USER NAME; CLEAR-DEFAULT-DIRECTORY
of the entered floppy nothing (twice), of an unknown name or a released floppy DIRECTORY NOT ENTERED. Carve (L07
006-S3FS): CDDIR 141403B, shared with SET-DEFAULT-DIRECTORY (CMDIR 141401B), looks the directory up, gives 053B USER
IS ENTERED when word 25 of the entry is not 0, else clears bit 14 of word 0; CRFRI 146763B and SFRIA 147311B are the
typed commands' routines already built. Fixed: the friend commands' ND-100 doors run the typed routines; CLEAR-
DEFAULT-DIRECTORY has an ND-100 door: not entered DIRECTORY NOT ENTERED, a directory that is no default one nothing.
Tests test_ds_friend_and_directory_doors in test_command_files (they failed first). Open, stop by name: a parameter
left out; CLEAR-DEFAULT-DIRECTORY of the main directory, or of a default directory (the mark is the host's,
MonDirectoryInfo.is_default, and ndmonlib cannot clear it); what word 25 counts is not read. The DS installer runs
the friend commands after a 241B NewUser to a user not yet named (the NOTIS lane reads it). Not run on sintranx.

## M216 - USER-STATISTICS with the start of more than one user name stopped as not measured (fixed 2026-12-24)

USER-STATISTICS (317B and 70B) refused a name that is the start of more than one user name. The NOTIS lane measured
it on lane 2 (run ~/notis-lane/l2/nust1, wp1w-ds.img with NOTIS user 10 and NOTIS-DS user 11): NOTIS and NOT each
printed both blocks in user-index order, the normal one-user block each, nothing between them and no error;
NOTIS-DS printed only its own; to a temporary file the same text with even parity, nothing on the terminal. The L07
carve (USEST 145376B) is one loop over the user entries with a print for each user that fits. Fixed: every user that
fits is listed; a user whose values are not known still stops by name before anything is printed. Tests in
test_command_files (nust1: RON, RONNY and RONNY-DS; they failed first). Not rerun here: the NOTIS DS install on
sintranx.

## M215 - 236B SetPermanentOpen answered error -1 to every call (ND-100 form built as measured, 2026-12-24; ND-500 form open)

mon_236B_SetPermanentOpen.c was the generated stub: from an ND-500 program it answered error -1 to every call, an
answer SINTRAN III never gives (from an ND-100 program 236B had no calling form and stopped by name). It blocks the
PLANC linker's SET-DOMAIN, which runs 70B SET-PERMANENT-OPEN 101B (the application lane; on lane 2 SET-DOMAIN printed
no error and no file 101B was left after EXIT, WSL ~/app-keep/spo2).
Read in the L07 carve (NDInsight re/mon-analysis/236B-SetPermanentOpen and segments-ref/006-S3FS): SETPO 072465B
walks the open-file table, tests bit 14 of entry word 7 and sets bit 15 of it, the permanent mark (072575B-072577B);
FCLOS (067612B) runs FCL1 over every file for -1 and -2, and FCL1 (070003B-070011B) passes over an entry with bit 15
set when the argument is -1. SET-PERMANENT-OPEN's worker (006-S3FS 124542B) reads one number and calls SETPO (MON
lane low).
Lane 2, ND-100 (probes MHPOA and MHPOB, WSL ~/mh2-l2/po-run; MHP-A and MHP-B made with CREATE-FILE, opened with access
0 as 101B and 102B): 236B on 101B skipped, A D T X as loaded, and again; 236B on 77B (no file) and on 1 (the terminal)
skipped. After 43B -1 a MON 2 byte to 101B skipped and to 102B gave 123B; in the next program on the terminal the
same. Built (2026-12-24): OpenFileEntry.permanent, mon_file_table_set_permanent, close-all -1 and the program's end
pass over a marked file, -2 closes it; the ND-100 calling form from the YAML; numbers other than an open file, 1 and
77B stop by name (not measured; the carve's errors 132B and 133B were not reached). Tests: test_mon_handlers
test_236B_set_permanent_open (the close-all check failed with the skip taken out), test_command_line
set_permanent_open_stops. Open: the ND-500 form (stops by name), other numbers, and 70B SET-PERMANENT-OPEN wired to
mon_file_table_set_permanent (MON lane low).
- 2026-12-24 (MON lane low): the command SET-PERMANENT-OPEN built, typed and through 70B from an ND-500 program,
  both through mon_file_table_set_permanent. Typed, lane 2 (the application lane, SYSTEM on terminal 1, WSL
  ~/app-keep/spt): an open file (101 after OPEN-FILE): nothing printed, and the end of a program and CLOSE-FILE -1
  leave it open; a number no file is open under (150, 150B, 66D, 102B): NO FILE OPEN WITH THIS NUMBER; no number:
  FILE NUMBER (OCT): asked, an empty answer back at @. CLOSE-FILE -1 with the scratch file open now closes all but
  100B and the marked files (it stopped by name), and CLOSE-FILE -2 closes every file, 100B too (spt). Through 70B:
  "SET-PERMANENT-OPEN nnnB" and the linker's own "SET-PER-OP,nnnB" on an open file, nothing printed (spo2). Tests:
  test_command_line (the SET-PERMANENT-OPEN block after LIST-OPEN-FILES TERMINAL) and test_mon_handlers
  test_callcommand_70B_set_permanent_open, both failing before the code. Still stopped by name (not measured): an
  open file's number written with B or D when typed, the scratch file 100B, numbers outside 100B-177B; through 70B
  any form but octal with B, a number not open, and no number.
- 2026-12-24 (MON lane low): NOTIS-ID's 70B/317B texts from an ND-100 program built, as lane 2 answered them in MON
  lane low's boot 2 (probe NIDPO, nd-lang tools/image/lane2-commands/MLB2.cmds; transcript in WSL ~/mlow-b2/run; 317B
  and 70B are one body): "SET-PERMANENT-OPE 102," on the open 102 printed nothing and marked it; "CLOSE-FILE 102" on
  the marked 102 printed nothing and closed it; then, 102 not open, SET-PERMANENT-OPE gave CR LF NO FILE OPEN WITH
  THIS NUMBER CR LF and CLOSE-FILE nothing. Each back at P+1, A D T X as loaded. Taken from an ND-100 program: only a
  plain octal number 100B-177B (SET-PERMANENT-OPEN followed by the empty field of its comma). Every other form from
  an ND-100 program stops by name. Test: test_mon_handlers test_nd100_70B_notis_id_files (failed before the code).

## M214 - 323B SegmentOverlay answered P+1 with a step left out when the host had no hook for it (fixed 2026-12-24)

Three steps of SPLRE were skipped without a word when the host gave no hook for them, and the call still gave P+1:
SegmentNo 0 with RSEGM 0 wrote no swap copy with no nd100_swap_write (WSEGX 071134B); an area page past the
segment's pages was not given back from the swap copy with no nd100_page_back (nd-lang probe M2SP); and with no
nd100_pit_read the test for the program's own copy of a page (WPM) was left out. nd100x's MON-call host gives all
three, so no measured run went through these paths; a host without them now stops by name. Found while checking
323B for the silent lane's P2-2 (PG-BATCH-2 and four more programs repeating 34B 33B 27B 323B on sintranx); that
loop is the programs' own: lane 2 repeats the same four calls with the same registers (silent lane, WSL
~/silent-lane/p22l2/r.PG-BATCH-2-K66.t/run/emulator.err), so P2-2 is not a 323B fault. Tests: test_command_line
segment_overlay, 3 checks failed before; test_mon_handlers' 323B helper now gives a swap-write hook.

## M213 - 50B of a file in an entered disc image: the open is refused because the file has no host device and inode (fixed 2026-12-24)

The NOTIS lane's ID install on sintranx (run ~/notis-lane/sx/sid2, call #80):
`(211093A00-EN-01D:FLOPPY-USER)IN-DS-ID-EN-A00:INIT` on the entered floppy stops with "the host does not say which
file ndfs:0/FLOPPY-USER/IN-DS-ID-EN-A00.INIT is (device and inode)"; lane 2 opened it (skip, A 102B, run
~/notis-lane/l2/nida5). The look-up is right; the stop is share_key in mon_file_table.c, which on POSIX calls stat()
on the host path to find out whether the file is open already, and a file inside a disc image is served only through
the host's file entry (mon_hf_open), so stat() fails (read by the core lane in 643069f, checked here in the code).
The host's stat entry (MonHostStat) gives no identity. Fixed: a file the local stat() cannot see but the host's stat
says is there is keyed by its path, as the Windows build keys every file (a file in an NDFS image has one path, its
directory entry); a path key matches only the same path, never a device-and-inode key. The check is
mon_file_same_host_file (mon_file_table.h); test same_image_file in test_host_files (two opens of the same ndfs: path
are one file, two files of one image are not, a path neither side has cannot be told; it did not link before). Not
rerun here: the NOTIS lane's ID install on sintranx.

## M212 - 50B of "(:)NAME" stopped by name (fixed 2026-12-24)

The NOTIS lane's RG install on sintranx (run ~/notis-lane/sx/srg2, call #839): `(:)INST-RG-100-C:PROG` stopped with
"a directory or user part of this length in (DIR:USER)". Lane 2 (run ~/notis-lane/l2/nrg1): P+1 with A 56B, NO SUCH
FILE NAME, and the install went on. "(:)" is the logged-in user's own directory (mon_path.c, L07 carve SEPOB); the
(DIR:USER) look-up of M205 now leaves it to the path. Test test_50B_colon_own_directory (2 checks failed first): a
name not there gives NO SUCH FILE NAME; a file there is opened (that half from the carve and the 70B DELETE-FILE
(:)NAME measurement of lane B, not measured for 50B itself).

## M211 - USER BREAK AT    2176B in MONED's line read: one CR LF too many before the @ on sintranx (fixed 2026-12-24)

Silent lane row P2-1 (nd-lang docs/measurements/silent-rows-2026-12-23.md): ESCAPE in GREP's and FONTLOAD's line read
(1B device 0, no 300B handler, M187) gave "\r\nUSER BREAK AT    2176B\r\n@" on lane 2 and the same with one more
"\r\n" before the @ on sintranx. ndmonlib wrote the whole end text but did not set MonLastError.end_tail_written, so
the host added its program-end CR LF. Now 1B device 0 sets it after the line (test: the GREP check in
test_mon_handlers failed first). Not changed, not measured byte for byte with the @: the other ndmonlib paths that
print USER BREAK AT (70B's question, 134B ExitRTProgram); whether the host adds a CR LF there was not compared.

## M210 - DUMP-PROGRAM-REENTRANT and LOAD-REENTRANT-SEGMENT with an ambiguous or missing :PROG at the @ prompt (built as measured, 2026-12-24; in a MODE job partly open)

Found by the NOTIS lane: UE-LOAD's DUMP-PROGRAM-REENTRANT stopped "a file whose open answers -47 (not measured)" where
the test root held two files for one short name. Lane 2 (the NOTIS lane's run nwp9, typed at @ as SYSTEM, nd-lang
docs/measurements/notis-lane-2026-12-23.md): DUMP-PROGRAM-REENTRANT NTEST-X (NOTIS)NOTIS-D and LOAD-REENTRANT-SEGMENT
(NOTIS)NOTIS-D NTSEGX printed CR LF, AMBIGUOUS FILE NAME, CR LF CR LF, then @; DUMP-PROGRAM-REENTRANT NTEST-Y
(NOTIS)NOSUCHPROG the same with NO SUCH FILE NAME. Built at the @ prompt (test reentrant_ambiguous_and_missing_file, 3
checks failed first): no segment and no subsystem made.

In a MODE job (lane 2, MON lane low, WSL ~/mlow-m210, as SYSTEM, `MODE (SYSTEM)AMBQJ:MODE,,`, two files
(SYSTEM)AMBQ-ONE:PROG and AMBQ-TWO:PROG): `DUMP-PROGRAM-REENTRANT NTEST-X (SYSTEM)AMBQ` printed CR LF, AMBIGUOUS FILE
NAME, CR LF CR LF, and the job went on with its next lines (LIST-REENTRANT listed no NTEST-X, then DATCL). Built (the
MODE lines in reentrant_ambiguous_and_missing_file, 2 checks failed first). Still stopped by name in a MODE job, not
measured: LOAD-REENTRANT-SEGMENT of an ambiguous name, and DUMP-PROGRAM-REENTRANT of a missing file. A missing file in
LOAD-REENTRANT-SEGMENT stops by name everywhere (not measured).

## M209 - 245B GetNameEntry: the name index of an entered device was answered as no device (part open, 2026-12-28)

**Built 2026-12-28 (the owner's answer to Question 67).** With FLOPPY-DISC-1 entered, 245B gives its device-name entry
words 0 to 15B as MON lane high's probe MHNE read them (the skip, A D T X as loaded, buffer words 14 and 15 not
written). The entry is one table, `mon_sintran_device` in `src/support/mon_host_files.c`, shared with 244B. Test:
`test_nd100_244B_entered_floppy_words` in `test/integration/test_mon_handlers.c`. **Still open:** any other device
name (DISC-SCSI-1, FLOPPY-DISC-2 ...) has no measured entry and stops by name; the array GNAMA copies from (127510B)
is filled while SINTRAN runs, by code not yet found.


mon_245B_GetNameEntry.c gave 14 words of 0 for every name index 1 to 23B. Lane 2's zeros (nd-lang probes MB9B to
MB9E, M2NE) were measured with only the main pack entered. Since 243B gives an entered device its name index
(FLOPPY-DISC-1 1 with the floppy entered first, probes MONFK, MONFK2), UE-INSTALL-C calls 245B with T 1 after
entering 210518C03-SW-01D on sintranx (~/app-keep/ue-m2, call #186) and got zeros. Now an index the host gives to an
entered device (MonDirectoryInfo.name_index) stops by name; an index no device has keeps the zeros. Test lines in
test_nd100_243B_entered_floppy: name index 1 failed before the change (1 check), name index 2 passed before and
after. Open: DISC-SCSI-1's name entry on lane 2, and whether the host can give the words it needs (the capacity of a floppy image, the device's
transfer routine and LDN are SINTRAN's own). Until measured, UE-INSTALL-C stops at 244B first (M207) and would stop
here next. The plan page's stop #3 (245B name index 23B, INST-BASY-I05) is already closed: MB9E gave zeros for 23B
(round 28) and the handler answers it.

2026-12-24, MON lane high, lane 2 (probe MHNE, WSL ~/mh2-l2/ne-run, floppy ND-disk-00178 entered on FLOPPY-DISC-1
unit 0, DIR INDEX 40; buffer 052525B, A 11B D 22B): name index 1 gave the skip and FLOPPY-DISC-1' (words 0-7
043114 047520 050131 026504 044523 041455 030447 000000), word 8 000000, capacity 000232B, sector size 000400B,
flags 020401B (bit 13 single user, bit 8 floppy, subunits 1), transfer routine 030656B, semaphore LDN 001146B;
words 14 and 15 not written. These are words 0 to 15B of the device-name entry the ND-500 lane read live at
D:166352B (words 11B-15B equal), so 245B copies 14 words of SINTRAN's device-name table (GNAEN 107217B GNAMA, T
16B). Name index 0 gave the pack's words as MB9B; 2, 3 and 4 gave 14 words of 0. A D T X as loaded. The capacity
232B (154 pages) is not the floppy image's size (1310720 bytes, 640 pages), so it is SINTRAN's own word for the
device; where it comes from is not read. The handler keeps stopping by name: the host gives no device-name entry
(the same interface gap as M207, Question 67).

Where the 14 words come from, 2026-12-24 (MON lane high, byte search of the L07 carve, NDInsight
tools/sintran-segment-carver/versions/L-VSX-500/segments). The FLOPPY-DISC-1 entry that lane 2 returned is a fixed
table in segment 101-S3DNAM; 100-S3SDNAM is byte-identical. It starts at word 2352B: the name in 8 words, then 0, 232B,
400B, 020401B, 030656B, 001146B. FLOPPY-DISC-2 follows with the same words and LDN 001157B. The table is uneven: names
are followed by their words with no fixed spacing, and SC-...-R disc entries come before it, MAG-TAPE-1 and -2 after.
So the capacity 232B and the other words are SINTRAN's own data, set when the system was generated. They are not read
from the floppy image. A host could not give them. What could give them is this table from the system being run, which
ndmonlib does not have (Question 67). Not built; the stop by name stays.
How 245B picks the entry, carved 2026-12-24 (MON lane high; L07 006-S3FS, NDInsight .../L-VSX-500/re/file-system-s3fs/
routines/107114-GNAEN/GNAEN.ASM and segments-ref/006-S3FS/006-S3FS.asm). GNAEN calls GNAMA (030235B) at 107217B. GNAMA
works out X = T * 16B + 127510B (MPY and ADD of the words at 030243B = 16B and 030244B = 127510B). 107220B-107225B set
T = 16B (14 words) and refuse with A = 174B when X is past 130140B (the word at 107247B). So there are 20 entries of 14
words, name index 0 to 23B, one after the other from 127510B. The get path (107250B-107261B) copies them with COPYB and
SUCPB into the caller's buffer. The resident image (resident/SINTRAN-DATA_commoncode.dis) holds 0 at 127510B and 127526B,
so the array is filled while the system runs. It is not the S3DNAM table as stored: there the entries are 14 words plus
3 more (FLOPPY-DISC-1 at word 2352B, FLOPPY-DISC-2 at 2373B), not 14 apart. Not read: which code fills 127510B, from
what, and in which address space COPYB reads it.
Read further, 2026-12-24 (MON lane high), and it does not settle:
- S3DNAM loads at 164000B (NDInsight .../L-VSX-500/segment-facts.json, segment 101, confidence high). The ND-500 lane's
  live entry at 166352B is 164000B + 2352B, so the device-name entries are S3DNAM's stored words, in place.
- 127510B-130140B lies in S3FS's own range (26000B-177777B, 53 pages). 006-S3FS.bin's words there are not name entries;
  they read as instructions. So the 006-S3FS.bin image was not the place to look.
- The only other code with the same base, limit and 14-word step is PNAMT (050231B, 006-S3FS). It reads or writes one
  or two words (,B 0 the word offset) of entry T. Its callers are not read.
- The 127510B and 130140B words also turn up in 030-S3SM5 (XGFDE), 070-S3SSM and 044-S3IDPIT. Those look like data
  words inside code, and are not read further.
So the carve contradicts the measurement: GNAMA's address for index 1 is 127526B, but lane 2 got the words that sit at
166352B. Either COPYB (resident 001224B, which works on page numbers, A and X shifted right 12B) maps 127526B to S3DNAM
through another page table, or the array at 127510B holds a copy. Neither is read. Removing the GUESS needs a lane-2
measurement: on a running L07, read 127526B-127543B in the file system's address space and 166352B-166367B, and compare
them. This is lane-2 work; nothing is built.

## M207 - 244B GetDirEntry: every directory index but 0 is answered as not entered (part open, 2026-12-28)

**Built 2026-12-28 (the owner's answer to Question 67: give all 21 words).** An entered floppy on FLOPPY-DISC-1
units 0 and 1 gets the skip, A and all 21 words. Words 5 to 20 are the directory's record, which the host reads
from the image (`MonDirectoryInfo.dir_record`, new). Words 0 to 4 and A are built from the device-name entry
(`mon_sintran_device`) as the L07 code does it (new-planc `docs/measurements/244b-colde-trace-2026-12-26.md`). The
test `test_nd100_244B_entered_floppy_words` compares boots 308 and 584 word for word, boot 248's skip and A 3, and
APPGB's unit 1 words; it failed 4 checks before the build.

**Still open:**
- sintranx must fill `has_dir_record` and `dir_record` (its `src/host/sx_discs.c`); until it does, 244B there
  stops by name as before.
- Word 2's high byte 044B is the measured value; the D it is built from (244b-colde-trace section 3.4) was not
  followed.
- Other devices, and units past 1, have no measured entry and stop by name.


mon_244B_GetDirEntry.c gives 21 zero words and A 1 ("no directory entered") for every index other than 0, and never
asks the host which directories are entered. On sintranx (fd2d585, ndmonlib 12e43f3, the application lane's run
~/app-keep/ue-m2, UE-INSTALL-C calls #184-#186) 243B now gives the floppy's T 050B as lane 2 does, then 244B with T
050B gets zeros and A 1, and the installer prints "Fatal error. Floppy directory not found."

Lane 2 (application lane, probe APPGB, ~/app-keep/gdir): T 050B with 210518C03-SW-01D entered gave the skip with A 3
and 21 words 100000 001145 022001 002620 117732, the name 210518C03-SW-01D in words 5-12, 040000 001146 040000 000776
000000 000462 000000 000001; T 051B with 210518C03-XX-01D 100000 011145 022001 002622 117735, its name, 040000 000774
040000 000776 000000 000462 000000 000001; an unused index A 1 and zeros. The words that differ between the two
floppies come from each floppy's own directory record. Open: what A 3 means (GDIEN not carved for it), where each
word comes from, and a host function that gives an entered directory's record. The ND-500 lane is measuring pack 0,
floppy 050B and SCSI 1 word by word. Until built, UE-INSTALL-C stops on sintranx.

2026-12-24, MON lane high: words 5 to 20 of both lane-2 answers are byte-equal to bytes 2016 to 2047 of the floppy's
first page (checked in python against ND-disk-00178.img.gz and ND-disk-00179.img.gz of the software archive, the
images APPGB ran on); on the disc words 0 to 4 are filler (040100B, 173366B), so SINTRAN writes them when it enters
the directory. mon_244B_GetDirEntry.c now looks the index up among the host's entered directories
(mon_hf_dir_entry): an entered directory other than the main one stops by name instead of the wrong "nothing
entered" answer; an index with nothing entered keeps A 1 and zeros. Still open, for the owner: MonDirectoryInfo
carries no directory record and no A value, and the host interface cannot read a disc's first page, so building
the answer needs a new host-filled field or call (an interface change). The ND-500 lane measured pack 0, SCSI 1
and floppy 050B and read the carve (new-planc docs/measurements/nd500-registers-2026-12-23.md section 27): GDIEN
copies 21 of the record's 30B words; A comes from GNFLA 050323B (3 when two device bits are 0, else 1); words 0 to
3 are written by ENTER (COLDE 133020B-133056B) from the device-name entry, the unit, the 243B name number and
index * 2 + 2500B; word 4 from a pointer not yet read (117732B for the floppy, 0 for SCSI). Not yet checked in the
carve by this lane.

The ND-500 lane, stepped live on lane 2 (WSL ~/n500-lane/rk; new-planc docs/measurements/nd500-registers-2026-12-23.md
section 28, commit 8d5ee9f63; not re-run by this lane):
- A is read from word 13B of the device-name entry (GNFLA 050323B: record word 2 AND 377B gives the name entry,
  GNAMT with X 13B). Read at GDIEN 107267B: pack 002001B A 1, SCSI 002021B A 1, floppy 020401B A 3. A is 3 when
  bits 10 (002000B) and 6 (000100B) are both 0, else 1. What the two bits mean: not known.
- Bit 8 (000400B) of that word is set only for the floppy; COLDE tests it to start the directory index at 40.
- Word 0 of a record: COLDE 133025B stores 0; 140721B stores 150000B (how bits 14 and 12 get set is not read);
  TER20 066652B-066662B counts the low 10 bits up and 071356B down again. So the low 10 bits change while the
  machine runs (the pack read 150001B at the probe's moment); what they count is not known.
- Word 4 (the ND-500 lane, section 29, commit 29c95d9b4, run WSL ~/n500-lane/w4; floppy 00178 entered on
  FLOPPY-DISC-1 unit 0, DIR INDEX 40): at COLDE 133047B the frame word ,B26 was 177623B and ,B2 0, and the load
  at 177623B + (,B2 >> 12) gave 117732B, stored at 133056B. 177623B is the word just after the device-name table
  that starts at 164000B (GNNAM, literal at 133334B). For the main pack ,B26 was 0, so word 4 is not written.
- Where ,B26 comes from (section 30, commit 9faa76e6f, run ~/n500-lane/w5): 132652B-132656B load the double word at
  word 16B of the device-name entry into ,B25 ,B26. The floppy's entry (D:166352B, read live): FLOPPY-DISC-1' in
  words 0-7, then 11B 000232B, 12B 000400B, 13B 020401B, 14B 030656B, 15B 001146B, 16B 001145B, 17B 177623B (what
  11B, 12B, 14B and 15B mean: not known). The main pack's word 17B is 0.
- 177623B is ENNNT (006-S3FS.symbols.txt line 793), read by COLDE as a table by unit: unit 0 117732B (stepped),
  unit 1 117735B (APPGB at 51B). In SYMBOL-2-LIST 117732B is SX1D and 117735B SX2D. GUESS, NOT VALIDATED: the
  floppy units' data fields, so word 4 is SINTRAN's own data-field address for the unit.
So for a floppy: words 0 to 4 are SINTRAN's own (running count, unit and device word, name number, index * 2 +
2500B, the unit's data-field address), words 5 to 20 come from the disc, and A from the device-name entry's word 13B.
So a record the host reads from the disc would not give words 0 and 4: part of the answer is SINTRAN's own running
state.

Lane 2, MON lane low's boot 4, 2026-12-24 (probe MONRJ, the registers INST-RG-100-C02 uses: D 27B, A and X the buffer;
WSL ~/mlow-b4/run/transcript.txt lines 300-327, checked by MON lane high). As SYSTEM, LIST-DIRECTORIES-ENTERED gave
DIR INDEX 0 PACK-ONE and DIR INDEX 40 FLOPPY-DISC-1 UNIT 0 210193C02-EN-01D. Printed as T, N or S, then A D T X after,
then the 21 words:
- T 050B: skip, A 3, D 27B, T 050B, X the buffer. 100000 001145 022001 002620 117732, the name 210193C02-EN-01D in
  words 5-12, then 040000 000774 040000 000776 000000 000462 000000 000001.
- T 0: skip, A 1, D 27B, T 0, X the buffer. 150001 001100 000000 002500 000000, PACK-ONE' and zeros in words 5-12,
  then 040000 044374 040000 044376 000000 044044 000000 011572.
Words 0-4 of the floppy are the same as APPGB's 210518C03-SW-01D at 050B; words 13-20 match APPGB's 051B floppy,
not its 050B one (word 14 is 000774B here, 001146B there), so they come from the floppy, as noted above. The pack's
word 0 is 150001B again. Building still waits on the host-interface question above.

L07 carve of where words 0-4 and A come from, 2026-12-26 (MON lane high, reading only). The page is new-planc
docs/measurements/244b-colde-trace-2026-12-26.md. COLDE 132072B (006-S3FS), which ENTER-DIRECTORY runs, stores the
words at 133024B-133056B:
- A: GDIEN asks GNFLA 050323B for word 13B of the device-name entry. GNFLA takes the low byte of word 2 of the
  directory entry as the name index. A is 3 when bits 10 and 6 of that word are both 0, else 1.
- Word 0: 100000B when bit 13 (single user) of the device's flags word is set. A is 0 at that point.
- Word 1: word 16B of the device-name entry (001145B for FLOPPY-DISC-1), with the top four bits of B+2.
- Word 2: (B+2 shifted left 8) OR the name index. The high byte is B+2's low byte, built from a number D shifted
  left 1; where D comes from is NOT VALIDATED.
- Word 3: directory index * 2 + 2500B (the constants are at 133165B and 133166B).
- Word 4: the word at (word 17B of the device-name entry, 177623B in S3DNAM) + the top four bits of B+2. S3DNAM
  holds 117732B and 117735B there, the two measured values. This corrects the line above: 117732B and the others
  are the resident arrays SX1D, SX2D, SX3D, SX7D and SX4D (2 or 3 words each, read in the L07 resident
  SINTRAN-DATA source), not data fields. What SINTRAN keeps in them is NOT VALIDATED.
- That the top four bits of B+2 are the unit number fits both floppies and is NOT VALIDATED.
So every one of words 0-4 and A comes from SINTRAN's generated device-name data or the directory index, not from
the disc. Which words an installer reads is still not measured (MHR23). Words 16B and 17B are measured nowhere yet:
probe MHNE got words 0-15B only through 245B. Lane-2 row MHR27 (new-planc tools/image/lane2-commands) reads them by
debugger.

## M206 - Making a host path made the user's folder: a look-up made folders (closed, 2026-12-24)

mon_translate_path made the folder of the file's user on every call, also for a look-up of a file that is not
there. A look-up of a short user (the NOTIS installer's `(211093:F)IN-`, M205) so made a folder F on the floppy,
which then fitted the short user F exactly; any look-up of a name for a user with no files left an empty folder.

Built (tests failed first: test_directories, test_host_files, test_private_file): making the path makes nothing. The
folder is made where a file is made: mon_hf_open with w or a, mon_hf_rename to a new name, and
mon_file_create_private, through the new mon_hf_make_parent_dir (so through the host's own make_dir entry).
test_host_files had pinned the old side effect ("the user's folder is made by the host" after a look-up); it now
checks that a look-up makes none and that a rename makes the folder through the host. The scratch-file open and
the dump folder already made their own folders. Not checked: callers in nd100x, nd500x and sintranx that write
outside these ndmonlib routes and counted on the folder being there (none found in ndmonlib itself).

## M205 - 50B with (DIR:USER) on an entered floppy, directory and user whole or short: built as measured (closed, 2026-12-24)

Found by the NOTIS lane: IN-DS-ID-EN-A00 opens `(211093:F)IN-` with default type INIT, and sintranx answered 073B NO
SPACE IN DEFAULT DIRECTORIES; lane 2 opened the floppy's file. The open checked the user part (FLOPPY-USER, F) against
the main directory's users (047B, then the no-pages rule's 073B) instead of the entered directory's users. A second
defect stood behind it: mon_translate_path makes the user's folder, so a short user once looked up made a folder of
that short name, which was then its exact fit.

Measured on lane 2 (nd-lang probe MONFN, the NOTIS lane, run ~/notis-lane/l2/prbfn1, SYSTEM, floppies
210691C02-EN-01D and 211093A00-EN-01D entered): (210691:FLOPPY-USER)DS-INSTALL, (210691:F)DS-INSTALL and
(211093:f)in- opened (skip, A the file number, D T X kept); (21:FLOPPY-USER)UE-RENAME-A01:PROG 027B and
(999:FLOPPY-USER)DS-INSTALL 026B at P+1.

Built (test_nd100_256B_entered_floppy, 4 of 5 50B checks failed first): the open finds the directory and the user with
mon_name_owner, before the host path is made, and opens the name with the whole directory and user; 50B gives 027B
from an ND-100 program. Open, not measured and stopped by name: a user the directory does not have (046B) and a short
user that fits two (045B) at an open; the file number lane 2 gave (101B, not the first number 100B) was not followed.

## M204 - 70B LIST-FILES to an output file, from an ND-100 and an ND-500 program: built as measured (closed, 2026-12-24)

Found by the application lane: ND LINKAGE-LOADER H02 at SET-DOMAIN "HELLO-N" gives 70B
'LIST-FILES,DES-FIL:DESC,DESCRIPTION-FILE:DESC' from the ND-500, and sintranx stopped at mon_70B_CallCommand.c:105
("the command LIST-FILES is not built here": LIST-FILES was open to ND-100 programs only, and only to TERMINAL).

Measured on lane 2 (MON lane low 2026-12-24):
- nd-lang probe M70L (ND-100, SYSTEM, a copy of the application lane's PLANC run pack): back at P+1, A D T X as
  loaded; (SYSTEM)DESCRIPTION-FILE:DESC then held only "FILE 52 : (PACK-ONE:SYSTEM)DESCRIPTION-FILE:DESC;1" CR LF,
  even parity (52 bytes; it had been the 22528-byte binary file).
- nd-lang probe nd500-probes/M70LG.PLNC (ND-500, LANE2), all with no error return: to TERMINAL with no file
  fitting, nothing; to DESCRIPTION-FILE:DESC while LANE2 had none and (SYSTEM)DESCRIPTION-FILE:DESC was on the pack,
  CR LF NOT WRITE ACCESS CR LF; after CREATE-FILE, the file held "FILE 1 : (PACK-ONE:LANE2)DESCRIPTION-FILE:DESC;1"
  CR LF; to TERMINAL, that line.

Built: LIST-FILES is open to both programs' 70B, and an output file is written as at the @ prompt (run_list_files,
output_write). Tests in test_command_files.c (3 checks failed first).

## M203 - 60B: the file form of an ND-500 start (ND (USER)NAME) has no 130B; the 6B names the domain (built); the host's place of it open (open, 2026-12-24)

Found by the application lane's Ada run on sintranx (`ND (ADA-COMMON)ADA-COMPILER-A00`, ~/app-keep/ada-m3): ndmonlib
stopped at 10B with "function 10B before 130B and 56B named the domain and its start: not measured".

Measured on lane 2 (MON lane low 2026-12-24, a copy of the application lane's adahi-run.img, user ADA-TEST,
`ND100X_GUEST_MON_TRACE=1`, dumps at the 7th and 8th MON 60 with `ND100X_GUEST_MON_DUMP`): the same command started the
compiler ("ADA :"). ND-500-MON-J made 16 60B calls, by list address 272 322 365 365 374 272, 001231B four times, 326
(10B) 317 304 463 (12B) 304 301. The dump at the 7th call had code 55B at list 001231B, the dump at the 8th code 6B with
P1 "(PACK-ONE:ADA-COMMON)ADA-COMPILER-A00'". The four 001231B calls had D 040300B, 11B, 11B, 77B, the same as the
sintranx MON log's 55B, 6B, 6B and 56B (~/app-ue/logs-bas72-cmp-ada/ND-500-MON-J-20261224-120827-T36-1.LOG), so they are
55B, 6B, 6B, 56B (the 9th and 10th call not dumped: by their D and list, NOT VALIDATED by a dump). No 130B in the file
form: ndmonlib's rule that 130B names the domain was wrong for it.

Built (test_nd100_60B_domain_file_form, 3 checks failed first): when no 130B has named the domain since the last place,
the first 6B's P1 up to the apostrophe is the domain; 56B gives the start; 10B asks the host to place
"(PACK-ONE:ADA-COMMON)ADA-COMPILER-A00". A 6B with no 130B whose P1 has no apostrophe stops by name.

Open, NOT VALIDATED: what sintranx's host (subsys/nd500/nd500_domain.c, stage) does with this name. Its code takes a
name with a directory as a :DOM file only; whether (ADA-COMMON)ADA-COMPILER-A00:DOM exists in the test root, and so
whether the Ada run now gets past 10B, is not checked. The next Ada run on sintranx with this commit says.

## M200 - 60B 161B, DEFINE-STANDARD-DOMAIN of a :DOM file: built as measured; record words 4-5 not decoded (open, 2026-12-23)

Measured on lane 2 by the ND-500 lane (nd-lang `docs/measurements/nd500-registers-2026-12-23.md` section 20, nd-lang
51a968a01): DEFINE-STANDARD-DOMAIN PLANC2,(DOMAIN-USER)PLANC-500-G00 in ND-500-MON-J made one 60B 161B, list 002601
(161B) 000525 011101 000000 000031 000722. The record (word 1) has the name, P and THA where 127B's has them, words 4-5
1 and 3, words 6-8 0; word 2 is the domain file ended by an apostrophe; the answer is the skip, A 0. SINTRAN's side
is one body with 127B (5P-P2-MON60.NPL 033512B: copy the record to the MON 60 buffer, hand it to the ND-500 monitor,
FUNCS 161 5NDFS at 030-S3SM5 167744B, body 170164B, not read through).

Built (`test_nd100_60B_define_standard_domain_dom`, 3 checks failed first): 161B defines the entry as 127B does,
marked as one :DOM file (STANDARD-DOMAINS.json `"dom": true`); 130B and 10B then give the host's place() a
MonNd500StandardDomain with `dom` "<file>:DOM" and pseg and dseg NULL.

Open:
- record words 4-5 (1, 3): NOT VALIDATED. They lie in the name field of words 0-6, where 127B's records hold bytes
  left over from earlier use; not kept. Decoding them needs 5NDFS's body (170164B) read through or a second :DOM
  defined on lane 2.
  Carve read in order 2026-12-23 (NDInsight L-VSX-500 re/ND500-SYSTEM-MONITOR/FUNCS-BODIES/FUNCS-domain-trace-cpu.ASM):
  the body first calls the routines whose addresses are at 170243B-170245B (043740B, 004414B, 170356B). 170356B
  copies with MOVEW to 170056B (T from 170515B, L 2000B from 170516B, source from B-66) and sets B-176 to 170077B
  (from 170517B); its loop at 170373B scans up to 77B entries of 3 words. The body's loop (170171B-170236B) walks
  those entries: an entry whose word 0 is not 0 gives, with 44B added, a pointer X, and the body takes X+0 to B-175 and
  the double words X+1 and X+3 (page sums). NOT VALIDATED: which records X points at, whether 170056B holds the 60B
  record, and so whether record words 4-5 reach these sums. Not settled from the carve this round; next: read
  043740B and 004414B and the 170056B layout, or define a second :DOM on lane 2 with other P/THA and compare.
- record words 7-8 other than 0 0 (every 127B record had 016523 000102): not measured, stop by name.
- a name of more than 13 characters, a file text over 79 characters: not measured, stop by name (as 127B).

## M202 - 243B GetDirNameIndex with an entered floppy: built as measured; the name index of other devices open (open, 2026-12-23)

The application lane found UE-INSTALL-C stop on sintranx: 243B with the short name 210518C03-SW (the floppy
210518C03-SW-01D entered) gave 026B, on lane 2 the skip. Measured on lane 2 (nd-lang probe MONFJ as SYSTEM, after
ENTER-DIRECTORY 210518C03-SW-01D,FLOPPY-DISC-1,0; LIST-DIRECTORIES-ENTERED: DIR INDEX 0 : DISC-75MB-1 UNIT 0 :
PACK-ONE, DIR INDEX 40 : FLOPPY-DISC-1 UNIT 0 : 210518C03-SW-01D): 210518C03-SW-01D, 210518C03-SW and 210518C took
the skip with A 1, T 050B; PACK-ONE A 0, T 0; QQNONE P+1 026B, D T X as loaded. So T is the directory index (40) and
A the name index.

Built (`test_nd100_243B_entered_floppy`, 4 checks failed first): 243B looks the name up among the entered
directories with mon_directory_find (GDIRI, whole or short), T the directory's index, A 0 for the main directory and
1 for FLOPPY-DISC-1 unit 0; the name may be 16 characters and the apostrophe (the YAML's 16 bytes were too few).

Open, each stops by name: the name index of any other device (where SINTRAN takes it from is NOT VALIDATED); a
short name that fits two entered directories (027B in GDIRI, not measured at 243B); a name of 17 or more characters.

## M197 - 70B from an ND-100 program: a text with no apostrophe is its first 103 bytes (317B the same, built); the 103 not explained (open, 2026-12-23)

SINTRAN III takes up to 103 bytes of a 70B text that has no apostrophe (nd-lang probes MSLY, MSLZ and MSL0 on lane 2,
2026-12-23). COPY-FILE with a quoted new destination and a source not there printed the source it read, then NO SUCH
FILE NAME: at bytes 72-81 and 75-84 the whole name, at 101-110 "KLM", from 111 on nothing (SOURCE FILE: was asked).
80 bytes followed by 0 bytes: the name, then ILLEGAL CHARACTER IN PARAMETER. The NOTIS installer INST-RG-EN-100 gives
such a text (94 bytes, then a 141B byte and a 0 byte, no apostrophe); lane 2 carried it out (DIRECTORY NOT ENTERED).

Built: the ND-100 fetch takes 103 bytes (70B_CallCommand.yaml), and with no apostrophe in them they are the line.

Open:
- Why 103 is not read in the code; only COPY-FILE was measured, so a command whose own buffer is shorter may cut
  sooner.
- 317B: measured and built in 8db3160 (probe UE8 on lane 2 as SYSTEM, new-planc tools/image/nd100-probes/UE8.MAC,
  2026-12-23). The same 103: 110 bytes with no apostrophe gave "KLM", an apostrophe at 104 read a source at 94-103
  whole, a source at 120-129 was not reached (SOURCE FILE:), 81 and 84 bytes followed by 0 bytes gave ILLEGAL
  CHARACTER IN PARAMETER. Closed for 317B.
- The A register after the error answers (31B, 54B, 127B, 200B in MSLY) is not explained; ndmonlib gives A as loaded.

## M198 - TRON-48-NO: one ESCAPE at a 1B wait on device 0 was answered P+1 error 0 (open, not reproduced, 2026-12-23)

In round 57 (sintranx 64fc3cf, ndmonlib 5287224) ESCAPE at TRON-48-NO's last 1B wait (165735B, T 0) gave "P+1,
error 0B" and the program ran on to ERROR 24 ILLEGAL INSTRUCTION (WSL ~/ts57-work/mon-logs/g5897-00). Lane 2 and a
rerun on the same binary gave USER BREAK AT 2176B (instruction lane, WSL ~/insn-lane/err/P-TRON-48-NO). MON lane
low's runs on that binary (fresh terminal, ESCAPE at the 1B wait at 161215B T 1) gave USER BREAK AT 161214B. No
commit between the round 56 and 57 pins changed the 1B device-0 path. NOT VALIDATED: that it depends on when the
ESCAPE arrives relative to the wait and the call made again.

## M196 - 60B load the control store and start the swapper: built as done; the check on an empty name not built (open, 2026-12-23)

ND FORTRAN-500-K02 makes 60B function thirty-seven (CSLOA, load the control store) and function fifty-four (RUNSW, start
the swapper) as its third and fourth 60B. Lane 2 (ND-500 lane, nd-lang `docs/measurements/nd500-registers-2026-12-23.md`
sections 13 and 14): both back at P+2 with A 0 and D T X as loaded. Between the first and its return SINTRAN opened
`(SYSTEM)CONTROL-1-STORE:DATA` (056B, not there), then `(SYSTEM)CONTROL-STORE:DATA`, read it whole and closed it.

Built (Ronny 2026-12-23, plan page question 60: sintranx emulates the ND-500 at a high level): both give lane 2's
return and set SINTRAN's two states in MonNd500Cpu (`control_store_loaded`, `swapper_placed`, the states errors 2032B
and 2066B test). No file is read and no swapper runs.

Open:
- CSLOA on an empty name checks words 40B and 43B of the ND-500 CPU datafield and gives error 174B if either is not
  0. That was read in the code only (ND-500 lane), never measured, so it is not built.
- Nothing in ndmonlib reads the two states yet: the calls that would give 2032B or 2066B before them were not
  measured.
- What the two calls print on the terminal as the first ND-500 use after the boot was not measured (FORTRAN's run made
  15B first).

## M191 - Memory words outside a program's load range keep what the program before left; the two sides may leave different values (open, not measured, 2026-12-23)

- **What was seen.** ACCRT-F00:BPUN (LOAD-BINARY, block 110000B-117777B, start 110143B) tests the word at 223B
  (`LDA I *+107` at 110145B goes through the word at 110254B, which holds 223B), and its BPUN does not set that word.
  If the word is 0, the program calls 134B at 110147B and ends with `USER BREAK AT  110150B`. Otherwise it goes on to
  122B (device 530B, input part, wait flag 0) and 50B.
  - Lane 2, LOAD-BINARY ACCRT-F00 as the first program after log-in (nd-lang lane-2 run qacc, SYSTEM on
    terminal 1): `USER BREAK AT  110150B` through 134B. sintranx with a fresh session, and round 53: the same.
  - Lane 2 after five other programs (UE-FUNC-NO-B01, UE-PMAN-NO-B00, UE-PSERVER-C03, WERRA-TEXT-PROC and the
    ESCAPEs between them; run qrows2): 223B was not 0, 122B gave A 0, 50B gave 56B, `NO SUCH FILE NAME`. sintranx
    after the same five reached 122B once and stopped by name. That stop is not built on.
- **Another case.** The FMAC-1920C chain in M99: what the program before (and an ESCAPE at @) leaves decides the
  registers the next program starts with, and lane 2 and sintranx leave different ones.
- **What is not known.** What a terminal's ND-100 memory outside the loaded block holds when a program starts,
  on either side, after any given program. Neither side was read word by word. A fix needs that measured: a lane-2
  read of low memory after a known program, then the same in sintranx.

## M188 - mon_handlers failed once in a Release ctest; the failing check was not kept (open)

**Case.** On 2026-12-23 a Release ctest (a fresh build of 592f1ae's tree with MON lane high's uncommitted edits to
`mon_317B_ExecuteCommand.c`, `mon_70B_CallCommand.c` and `test_mon_handlers.c` in the same checkout) reported
`44 - mon_handlers (Failed)` once. The run's output was cut to its summary lines, so **the failing check and its
message were not kept**. That is the defect in the report, and it cannot be read now.

**Since.** mon_handlers passed alone in a fresh Release build of the same tree straight after. With the tree clean
(f3f83c9, MON lane high's edits committed), five full Release ctest runs in a fresh build all passed 57/57.

**Explanation, NOT VALIDATED.** The build may have caught MON lane high's files in the middle of an edit, so the
binary held a half-written test. Nothing was measured to show it.

**Next.** If mon_handlers fails again, keep the whole `ctest --output-on-failure` text and read the failing check
before anything else.

## M187 - 1B InByte, MONED line read: ESCAPE at GREP's first read prints no USER BREAK line; SINTRAN III prints `USER BREAK AT    2176B` (fixed 2026-12-23)

**Built (2026-12-23).** Shown for both programs. COS-CONN-TO-E02 calls 300B SetEscapeHandling (its MON at 131107B; the log gives the return address 131110B) before its `C-T: ` read, and its ESCAPE goes to its own handler (sintranx level-5 log, WSL `~/laneB-keep/mlow-sx-COS-CONN-TO-E02`). GREP makes no 300B call (`~/laneB-keep/mlow-sx-GREP`). So ESCAPE as the first key of a MONED read with no 300B handler now prints CR LF, `USER BREAK AT    2176B`, CR LF and ends the program (`moned_escape`, test row in test_mon_handlers). The earlier test row "no USER BREAK" came from the COS-CONN-TO-E02 measurement and was really the handler case. Bytes typed before the ESCAPE with no handler, measured the same day (lane 2, GREP, AB then ESCAPE, WSL `~/laneB-keep/qgab`): `AB` stays echoed, then CR LF, `USER BREAK AT    2176B`, CR LF, `@`. Built as that.

**Case.** GREP (SYSTEM, started by name), ESCAPE at its first silent read. Lane 2 prints CR LF,
`USER BREAK AT    2176B`, CR LF, `@`. sintranx (ndmonlib `moned_escape` in `mon_1B_InByte.c`) ends the program
and prints only CR LF `@`. FONTLOAD does the same (nd-lang docs/measurements/escape-user-break-lane2-2026-12-20.md
section 5). For COS-CONN-TO-E02 at its `C-T: ` read, lane 2 prints no line, and ndmonlib matches it. So printing
the line on every MONED ESCAPE would be wrong. The rule between the two cases is not known, and nothing is built.

**Measured on lane 2** (2026-12-23, one boot with both programs, debugger stop at S3CP ESCER 042314B, page table 045606B):

| Program | COBST 144324B | CMDFF 144326B | Printed |
|---|---|---|---|
| GREP | 2 | 144450B | `USER BREAK AT    2176B` |
| COS-CONN-TO-E02 | 0 | 0 | only `@` |

**Read in the L07 carve** (NDInsight re/segments-ref/003-S3CP; re/kernel-carving/TERMINAL-ESCAPE section 5):
- ESCER tests CMDFF first. When it is not 0, ESCER clears it and does not copy the program's P into the escape block. So 002176B, the address after ESCOP's SRB, is printed. That explains GREP's address.
- The only non-zero write to COBST in S3CP is 047363 (`STA I 35`, from the input datafield word 22, before the MON 70 at 047373). A breakpoint there did not fire for either program, so GREP's 2 is written somewhere else. Words that point at 144324B are also in S3FS, S3SFS, S3SMPIT, S3IMPIT and commoncode; not read.
- The USER BREAK text is printed at S3CP 050131-050141. The way in is 050120-050123:
  - `LDX ,B -146`: with B 144200B this is 144032B, the pointer to the terminal input datafield;
  - `LDA ,X 42`, `BSKP ZRO 150 DA`: when that bit is 1, the jump goes to 067101 and no text is printed.
  - That this bit is what tells GREP and COS-CONN-TO-E02 apart is NOT VALIDATED. The datafield at 142045B could not be read through the debugger.

**Who sets CMDFF** (read 2026-12-23 in the L07 carve; NOT VALIDATED on lane 2):
- The NPL source sets `CMDFFIELD` in three places: UDMA (RP-P2-MONCALLS 111115) and C3OUTX (112232), both for InString/OutString, and 3OUTX (11-CDR3 071423).
- In lane-2 traces neither GREP's nor COS-CONN-TO-E02's run calls 161B, 162B or UDMA. So for GREP, CMDFF comes from somewhere else.
- In the carve, every write of a value to the word that points at 144326B uses the same code: test a state word for 2, and if it is 2, save the level's registers into the escape block 144330B (`LRB`/`SRB`), then `CMDFF := B`. The places are:
  - S3FS and S3SFS at 027076-027110: the state word is COBST, through pointer 027202;
  - commoncode at 013106-013120: COBST, through pointer 013224;
  - commoncode at 017051-017063: the input datafield word 22;
  - S3IRPIT at 111015 and 112142: UDMA and C3OUTX.
- So CMDFF is set when COBST (or input datafield word 22) is 2 at one of those places. GREP had COBST 2; COS-CONN-TO-E02 had 0. Which call reaches 027076 or 013106, and what sets COBST to 2 when 047363 did not run, are not read.

**Word 42, measured 2026-12-23** (lane 2, WSL `~/laneB-keep/qw42`, stop at S3CP 050122B after `LDA ,X 42`):
- **GREP:** page table 045606B, X 142045B (the input datafield), A = 000040B. The bit `BSKP ZRO 150` tests is 0, so the text is printed, which matches the screen.
- **COS-CONN-TO-E02:** no stop at 050122B in page table 045606B. The only stops there were in page table 021606B, which is other code at the same address.
  - In this run the ESCAPE did not end the program. It stayed at `C-T: `, and the script's `LOGOUT` was answered `Illegal command`.
  - In the run before (`~/laneB-keep/qcob`), the same ESCAPE gave `@`.
  - In this run the debugger held the machine at the other stops around the time the ESCAPE was typed. Whether that lost the key is not known.
  - Correction: the 71B calls at 067201B and 067264B and the 72B call at 067327B are the command processor's own calls (B 144200B), not COS-CONN-TO-E02's (lane-2 MON trace, WSL `~/laneB-keep/qcct71`). That trace holds none of the program's own calls after the command processor's 105B at 067416B.
  - Lead, NOT VALIDATED: COS-CONN-TO-E02.PROG holds MON 300B (153300B) at file words 131507B and 432505B. If a 300B escape handler is on at its `C-T: ` read, its `@` comes from its own handler, and the rule would be: ESCAPE at a MONED read with no 300B handler prints `USER BREAK AT    2176B`. Breakpoints at those file offsets did not fire (`~/laneB-keep/qcct3`); that the file offsets are the program's addresses is not checked.

**Next.**
1. Read input datafield word 42 at the ESCAPE in both programs, either by a physical address or at a stop on 050120.
2. Carve who sets CMDFF. The NPL callers are UDMA (RP-P2-MONCALLS 111113-111115) and C3OUTX (112230-112232).
3. Find what COS-CONN-TO-E02's read is on lane 2. Its 71B, 4B and 3B calls just before the read are measured; what kind of read it is, is not.

Lane-2 files: WSL `~/laneB-keep/qcob` (this run), `~/laneB-keep/qesc2`, `~/laneB-keep/qesc`.

## M186 - 60B from ND-500-MON-J (`ND NC-A06`): what the place calls and RUNN give that is not used or not written (open, 2026-12-22)

Measured on lane 2 (lane B, the debugger at the MON 60 146256B, WSL `~/laneB-keep/q42/laneB-q42-calls.txt`): after
15B, 130B and 55B, ND-500-MON-J calls 160B twice, 56B, 10B, 1B (register 47B := 0), 142B and 12B RUNN; each comes
back at P+2 with A 0. Built (`mon_60B_N500M.c`, host calls `mon_nd500_domain.h`): 130B keeps the name, 56B keeps
the start address from its first area, 10B asks the host to place the domain and writes its 53 registers, 1B
writes one, 12B starts it through the host and waits until it stops, then writes the stop reason 0 0. Open:

- **160B's words are not used.** Its areas (053432B: 000101 000000 040000 000002 166276 ...; 001254B: 004000 ...)
  describe the segments to place; the host places the domain from its name instead, the one placing sintranx
  already has. What the words mean was not read.
- **RUNN's second area is not written.** On lane 2 RUNN wrote 40 words at 000306B: `SCRATCH-0001:NRF' ` and
  then binary words. What they are was not read.
- **Only an end by the program itself was measured** (NC-A06's EXIT: stop reason 0 0). Any other end stops by name.
- **The count in 10B's list (77B)** was not seen to cut the 53-register block; NOT VALIDATED.
- **10B after RUNN** was not called by NC-A06, so the registers at the stop are kept but not measured.

## M185 - 257B OpenFileInfo from an ND-100 program: a type, the own user or a shortened part in the name, and SYSTEM's files (built, 2026-12-22)

Round 51 (sintranx): XIN0001U-A00 (user UTILITY) stopped at 257B on UE-ERMSG--C:ERR with A the type ERR, and
UE-RUN-C03 (user USER-ENVIRONMENT) got 056B for UE-ERMSG-SW-D:ERR, the file being (SYSTEM)UE-ERMSG-SW-D00:ERR,
where 50B right after found it. Measured on lane 2 (nd-lang probes M2QT as SYSTEM and M2QU as LANE2):
- with the file open: MQT-AB-CD:ERR, MQT--CD:ERR and (SYSTEM)MQT-AB-CD:ERR the skip as the bare name;
  MQT-AB-CD:DATA, a type the file has not, 056B: the type in the name is the one used; after 43B 255B;
- as LANE2, SYSTEM's FMAC-1408D and the shortened FMAC-14 with type PROG, not open, 255B; ZZNOFIL 056B.
Built in mon_work_257B_OpenFileInfo (`test_mon_handlers`, 7 checks failed first): the own user part taken off,
the type in the name used, and with no user named SYSTEM's directory looked in after the own one, as 50B does.
Not measured, each stops by name: another user or a directory in the name, a version, quotes.
Round 52: XIN0001U-A00 got past the earlier stop and stopped on UE-ERMSG--C:ERR, a name that shortens two of SYSTEM's
files (UE-ERMSG-EN-C09 and -SW-C09), none open. Measured on lane 2 (nd-lang probe M2QV as LANE2, 2026-12-23): P+1
with 057B AMBIGUOUS FILE NAME, the type in A or in the name alike. Built (ndmonlib 34025a6, 2 checks failed first).

## M184 - 323B: the exits that leave ESCAPE off, read in the NPL; ERROR 15 and 16 measured (open, 2026-12-22)

**2026-12-25, ERROR 15 built (MON lane high), from MON lane low boots 68 and 69 (WSL ~/mlow-keep/b68-session.log, b69; rows M184A and M184B).** SegmentNo 1 now ends the program as lane 2 does: CR LF, "  ERROR 15 AT      4; ILLEGAL SEGMENT NUMBER", CR LF, "SEGMENT NO.:       1" (the segment 8 wide), CR LF, CR LF; the error device's report "ERROR   * 15B:17B * <date> * BAK01.4B", "SINTRAN III Runtime System", "Illegal segment number", "Segment...............1B" (mon_nd100_illegal_segment_number, the report builder shared with ILLEGAL MONITOR CALL). ESCAPE stays off after it: boot 68 typed WHO-IS-ON and LIST-FILES at @ and ESCAPE still gave nothing in the next program; boot 69 logged out and in, and ESCAPE gave USER BREAK. That is the rule ndmonlib had (mon_session_logout). NOT VALIDATED: the next program's 321B function 7 after ERROR 15 ("15", 2, the address) follows the rule measured for ERROR 00, 12 and 24 through the same 9ERRA path; ERROR 15's own was not read. Still stops by name: ERROR 15 for an area above page 200B (text not measured), and ERROR 16. Test test_mon_handlers "323B SegmentNo 1".

**Measured on lane 2 (2026-12-22, as SYSTEM on terminal 1, nd-lang probes M2E15, M2E16 and M2EZL):**
- 323B with SegmentNo 1: "ERROR 15 AT 4; ILLEGAL SEGMENT NUMBER", "SEGMENT NO.: 1", the program ended, @. The
  error log: 15B:17B "Illegal segment number".
- 323B with SegmentNo 300B: "ERROR 16 AT 4; SEGMENT NOT LOADED", "SEGMENT NO.: 300", the program ended, @. The
  error log: 15B:20B "Segment not loaded".
- After each one, in its own session: PM2EZL (prints L, then loops) was started and ESCAPE typed. No USER BREAK
  came; the loop went on, and a command typed after it was not answered. So both errors leave ESCAPE off for the
  programs after them, as the NPL reading below says.
ndmonlib against that: ERROR 15 for SegmentNo 1 stops by name, with ESCAPE left off. A segment number that no
segment table holds now stops by name with the ERROR 16 text (test test_mon_handlers, M2E16); a number above SGMAX
would be ERROR 15 instead, and SGMAX (a cell set at run time) is not kept here, so the text names both.

SPLRE turns ESCAPE off at its start (DFLAG bit 5IESC, RP-P2-SEGADM.NPL 071072B) and on again only in ESPLRE
(071043B-071053B), which only the normal end reaches. Three exits leave the bit set (nd-lang
docs/measurements/323b-carve-2026-12-18.md): ERROR 15 (CR15ERRD 071040B) and ERROR 16; the return at 071111B
when the program's background segment (RTREF.SEGM2+1) is not the one mapped as segment B (NSEGB; the NPL comment
says "SOMETHING WRONG, RETURN"); and the call made again after a wait for the swap resources (VENT), whose second
entry saves a DFLAG that already has the bit set.

What clears the bit after them, read in the NPL sources (NDInsight SINTRAN/NPL-SOURCE/NPL, every use of 5IESC;
this NPL revision is not L07, the L07 bytes were not searched): only ESPLRE, the log-out (CPRLOGOUT, RP-P2-1.NPL
072177B), and a TAD-only path (MP-P2-TAD.NPL 076502B). MON 71B and 72B (ESCOFF and ESCON in the NPL) work on
another bit, FLAGB 5ESCON. So by the reading, after one of those exits ESCAPE stays off on that terminal for the
programs after it, until the log-out.

ndmonlib (mon_323B_SegmentOverlay.c) against that:
- ERROR 15: the program is stopped and the bit is left off, and the log-out turns it on again
  (mon_session_logout). That is the same rule as the reading. ERROR 16 is not told apart (the segment-table words
  it tests are the same for the shells' segments).
- The NSEGB return: not modelled. ndmonlib has no mapped segment B to compare with. NOT VALIDATED: a background
  program on its own terminal always has its own segment as segment B, so the return is not reached there.
- VENT: not reached. The host's swap write does not wait.
Not measured on lane 2, because no round-47b program is known to reach these exits: the loop programs' 323B calls
come back at P+1 and loop on (M129). On lane 2 OES-NEXT-A00 broke once at ESCAPE (USER BREAK AT 304B), so its
calls did not all leave ESCAPE off. If a program is found that breaks on sintranx but never on lane 2, even after
a long wait, check this entry first: measure ESCAPE after an ERROR 15 from 323B, on the next program, before and
after a log-out.

The L07 bytes searched, 2026-12-24 (MON lane high). Picked because 323B is the 200B+ call that the most round-58
programs reach: 54 of them, counted from the MON logs in round 58's result files. In L07 the escape-off bit is bit
15B of the terminal datafield's DFLAG (word -12B). No other DFLAG bit name has the value 15B. Every BSET and BSKP on
bit 15B of a word -12B was listed in segments 003-S3CP, 025-S3IRPIT and 026-S3IMPIT and in the resident code:
- The three places the NPL names are in L07 at the same addresses: SPLRE's set at 071075B (STA -32 = SVDFLAG first),
  ESPLRE's test and clear at 071043B-071052B, and the log-out's clear at 072201B. So the NPL reading of 323B's own
  exits holds for L07.
- L07 has more clears than the NPL folder shows. 025-S3IRPIT: 047047B (beside a set at 047044B), 050024B, 050452B,
  060512B and 060541B (beside a set at 060514B). 003-S3CP: 041233B, 067330B, 075743B (beside a set at 075745B).
  026-S3IMPIT: 076703B. Resident: 013256B, which also clears TINFO (word -45B) bit 10B. It is the mirror of 025's
  051116B, which sets both bits. 041233B and 076703B have the same shape: clear bit 15B, AND word 42B with a
  mask, store -1 in word -7B.
- None of these extra places has 5IESC in the NPL folder. That folder is another revision, and its addresses do
  not line up with these segments. So which routines they are, and whether one of them runs at the @ after an
  ERROR 15 (and turns ESCAPE on again before the log-out), is not read. NOT VALIDATED either way.
Lane 2 measured one case: ESCAPE stays off for the next program after the error. ndmonlib does the same.
Not measured: whether some later step on that terminal turns it on again before the log-out. One such step is
any command at @. Another is a program ended by a normal 323B. This goes to MON lane low as a boot-5 probe: M2E15,
then M2EZL with ESCAPE, then a few commands at @ (for example WHO-IS-ON), then M2EZL with ESCAPE again, then
log-out, then M2EZL with ESCAPE. Run it with a physical write watch on the terminal datafield's DFLAG word,
logging P, the level and the new value. The P of the write that clears bit 15B names the routine.

## M183 - outputs of a 1-bank ND-100 program after MON 33B: SINTRAN writes them behind the alternative page table (built in ndmonlib, write_list_word; open until the hosts give it, 2026-12-22)

**SINTRAN III:** after MON 33B (A 240B) a 1-bank program's MON call outputs go behind page table 2. nd-lang probe
M2SGU on lane 2 (2026-12-22): 57B GetUserParam's five words and 262B GetSystemInfo's buffer were written behind
page table 2 only; the same words in the program's own page stayed 0. The parameters are read from there too
(M2SGR: 322B names, 50B file names; M2SGU: 56B's five words), and those reads are built (read_list_word).

**ndmonlib:** outputs go through MonNd100.write_word, into the program's own page table. MonNd100 has no writer for
the alternative page table, so a host cannot tell the library where SINTRAN would write. A program that reads an
output back after MON 33B through its own page sees the words SINTRAN would not have written there.

**Inputs measured since (2026-12-22, nd-lang probe M2SGX on lane 2):** 221B's page count (a double word at the address
in T) and 10B's block (an area at the address in X) are read from behind page table 2: a 2-page file was made from 0 2
there with 0 0 in the program's own page, and block 0 of the file held page table 2's 2222B, not the own page's 1111B.
Built: double words and every area (mon_area_get) are read through read_list_word (test test_calling).

**120B after MON 33B is refused (measured, not built):** nd-lang probe M2SGY (M2SGX with block 0): 120B with the
list (file, wait flag 0, buffer 3000B, block 0, count 20B 0) came back at P+1 with A 174B ILLEGAL PARAMETER; the
control M2SGZ, the same program without MON 33B, got A 0 and the words were written. Why SINTRAN refuses it is not
carved. ndmonlib does not see MON 33B (its 33B and 34B handlers are stubs; nd100x keeps the page tables), so it
carries out such a 120B: open. An area whose address is in a list is read like the 10B area; for 120B that read
is not reached on lane 2, and for 117B and the others it is not measured.

**2026-12-22, the switch signal (Ronny's answer to question 38):** ndmonlib now has the place the host tells:
mon_program_page_table_switched(bool alternative), true after MON 33B and false after 34B, kept in
MonProgram.alternative_page_table and cleared at every program load. 120B from an ND-100 program on the alternative
page table stopped by name (removed 2026-12-22, see the correction at the end of this entry). The
core lane wires nd100x to the call; until then nothing sets it.

**Input buffers at a register address after MON 33B (measured 2026-12-22, nd-lang probes M2IB and M2IC on lane 2).**
M2IB: TAB 0 in the program's own pages and 177777B behind page table 2; after 3B and 4B with strategy 7 (the user
table) no typed character echoed and each one broke on its own, so both tables were read behind page table 2 (the own
table would have echoed everything and broken on nothing). M2IC: 25B with D 2 on a block of 1000B (own) and 5000B
(page table 2) left word 2 at 005001B behind page table 2 and 001000B in the own pages, so the block is read and
written there; 330B for terminal 1 wrote "SY" (051531B) and word 11B = 1 behind page table 2 only. Built: every input
buffer at a register address is read through read_list_word (tools/gen_mon_calling.py; test test_calling). That covers
330B's buffer too, whose input read was not told apart (0 in both tables). The writes back (25B's block, 330B's
buffer) are outputs and stay open with the rest of this entry.

**Outputs measured and built (2026-12-22).** nd-lang probe M2WB on lane 2, after MON 33B: 7B's block (an area at X)
was written behind page table 2 only (2222B there, 0 in the own pages); 256B's text (at A) went behind page table 2
("(P"); 117B was refused with 174B, as 120B. Probe M2TS: 330B for terminal 47B (nobody logged in) wrote only word 9
(177777B) behind page table 2; word 0 kept 1010B there, and the own pages kept 1000B in both words. So every kind of
output measured goes behind page table 2: list arrays (57B), buffers at a register (262B, 25B, 330B), areas (7B),
texts (256B). Built: MonNd100.write_list_word beside read_list_word, and mon_nd100_put_word, which every generated
return and mon_area_put write through (NULL: write_word); the list entry an output array is found at is read through
read_list_word too (test test_calling, test_out_alt).

**Still open:**
- The hosts must give write_list_word, as they give read_list_word (nd100x and sintranx); that is a change to the host
  interface and waits for Ronny (Question 40 on nd-lang's plan page). Until then nothing goes wrong silently: with
  read_list_word and no write_list_word, mon_nd100_put_word writes the word into the own pages and reads it back
  through read_list_word. When the two page tables map the same page there (no MON 33B), the word is seen and the write
  stands, as before. When it is not seen, SINTRAN would have written it behind page table 2: the own word is put back,
  and mon_nd100_dispatch_call stops the call by name ("an output word at ... goes behind page table 2"). Test
  test_calling, test_out_no_writer (25B both ways). Not caught: a word the two tables happen to hold alike, and the
  writes that do not go through mon_nd100_put_word (none left in the ND-100 handlers that 27B used).
- 27B (measured 2026-12-22, nd-lang probe M2RD on lane 2): after MON 33B the RT description went behind page table 2
  only (words 0 and 25B 0 there, word 27B kept 2222B there, the own pages kept 1111B). Built: mon_27B_GetRTDescr.c
  writes through mon_nd100_put_word (test test_mon_handlers, M2RD).
- 117B and 120B after MON 33B: corrected 2026-12-22, see below. They are NOT refused.

**Correction, 2026-12-22 (lane B, MON lane low): 120B and 117B after MON 33B are carried out; the 174B was the
probes'.** Probe LBWA on lane 2 (a 1-bank ND-100 program, SYSTEM; WSL ~/laneB-keep/q33w): after 33B, 120B (count
20B, count 0, on a file opened before 33B) and 117B gave P+1, A 0; the file's block 0 held page table 2's 4444B, not
the own 3333B. The debugger trace showed SINTRAN's parameter fetch (level 1, 000577B-000673B) reading each list
entry behind page table 2 and getting file number 0 in M2SGY and M2WB, which go to `SAA 174` at 121322B: those probes
stored the file number with a P-relative `STA FN` between 174200 and 174000, and it did not land where SINTRAN reads.
With the number stored through X every call answered A 0. So the 120B and 117B results of M2SGX, M2SGY (case 3)
and M2WB above are not valid. UE-INSTALL-C01 at P=103626B on lane 2 (WSL ~/laneB-keep/queinst): the list at 53B
behind page table 2 is 44B 45B 020254B 51B 52B (the buffer address is in the list itself), P+1, A 0, and
X-COM-001:SAVE starts with the bytes behind page table 2 at 020254B. Built: the guard that stopped 120B after 33B
is gone; the generated fetch now reads an area's address from its list entry through read_list_word, as every other
list word (it read it through read_word: tools/gen_mon_calling.py), so the buffer, the list and the words it
points to are all read behind page table 2 (test test_page_table_switch_120B: 120B and 117B). Lane B's GUESS that
the ND-100 maps only register- or indirect-based data addresses through the alternative page table is NOT
VALIDATED here and is not needed for this fix.

## M194 - ESCAPE in a 104B wait: USER BREAK AT should give the word after the MON (open, 2026-12-23)

Lane 2 prints the address after the MON 104 when ESCAPE breaks a program waiting in 104B SuspendProgram: probe
TAH (MON 104 at 5B, USER BREAK AT 6B; nd-lang docs/measurements/type-ahead-2026-12-09.md section 2 case f),
COS-XFTRA-E02 (MON at 057162B, 57163B in three runs) and FTP-SERVER-C07 (100065B) (silent-rows lane, nd-lang
docs/measurements/silent-rows-2026-12-23.md). sintranx prints the MON's own address (57162B, 100064B), because the
104B wait is "made again after the wait" and the program ends with P still on the MON. A wait in 1B gives the
MON's address on both (CC-COM-100 154020B; probe MPEH). The printed address comes from the host's P at the end
(nd100x / sintranx), and ndmonlib has no way today to say "the break is after this call": a change there is the
core lane's to plan. Not built.

- Measured again 2026-12-23, probe MR1E (nd-lang tools/image/nd100-probes, WSL ~/laneB-keep/qmr1e): ESCAPE during a
  MON 1 wait for input at 5B printed USER BREAK AT 5B, the MON's own address; TAH's MON 104 at the same address printed
  6B. So the printed address depends on the call: 1B the MON, 104B the word after it. Where SINTRAN III sets the saved P
  for each wait is not read yet (L07 MESCA at 026-S3IMPIT 033156 sets ESCOP 002170 as the start; the copy into input
  datafield word 25 is not resolved).

- 267B, 2026-12-23 (MON lane high, from the silent lane's round 57): ESCAPE during a 267B wait ends the program on
  lane 2 (VISI-SERVER-A05 as ND-OPERATIONS: MON 267 at 075275B, USER BREAK AT 75276B, WSL
  ~/silent-lane/r57re/job23/transcript.txt; probe M2TU (77777B,4): USER BREAK, the address written in the 267B
  handler's comment as the MON's own, NOT VALIDATED against a kept transcript). sintranx made the call again
  #4242 times and never took the ESCAPE: 267B waited with no wake on a typed byte unless No Wait was armed. Fixed in
  ndmonlib: 267B waits as 104B (a typed byte wakes it; an ESCAPE ends the program with a user break; another byte
  waits for the rest, MONTO); test test_hold_267B_typed_escape (5 checks failed first). Open here: the printed
  address (the word after the MON for VISI-SERVER, as 104B), and checking it on sintranx with VISI-SERVER.

- Boot 289, 2026-12-26 (MON lane high's row MHR19B): none of the row's debugger stops fired, so it gave no saved P
  for any wait. Low priority; no new boot is planned for it.

## M193 - 60B: function 23's P+1 return measured and built; function 0's first-use A explained and built (closed, 2026-12-23)

- **23B, closed.** Probe MR23 (nd-lang tools/image/nd100-probes, MRVH with D stored alone) as the only probe after a
  boot (lane 2, MON lane low, WSL ~/laneB-keep/qmr23): 15B skip; 23B at cell 0 and at 7777B both P+1, A 002034B,
  D 11B T 4 X 4 as loaded, the data area untouched; 16B skip. MRVB then MR23 in one boot (qmr23b): MRVB's 0B printed
  the load lines, and MR23's 23B then gave the skip with the nine words. So the P+1 is "the ND-500 not started yet
  since the boot", not "the first program". Built in ndmonlib (the 23B case of mon_60B_N500M.c, test in
  test_mon_handlers.c).
- **Why D was open:** probes MRVA, MRVB, MRVH, MRVI, MRVJ and MRVK stored the registers after MON 60 with STD then
  STT, so every "D" they printed was A (probe MR70, 8992603). D is as loaded for 0B, 15B, 16B, 23B (both returns),
  25B and 170B, all built.
- **0B's first-use A, open.** All first uses print the two load lines. MRVB as the only probe on the pack: A 002324B
  (MON lane high; again MON lane low, WSL ~/laneB-keep/qmrvb-a). MRVB first and MR30 second on the pack, MR30 run
  after MRVB (qmrvb-b): A 002007B. Also 002007B: MRVB first then MR23 (qmr23b), and the five-probe boot. The
  second probe runs only after MRVB, so what differs when MRVB runs is the pack (one more file put on SYSTEM before
  the boot), not a 15B and 16B before it. **But** (correction, same day) MRVB's :PROG as the only file put, run
  with lane2-commands.sh as SYSTEM under the debugger (no assembly or link before it; WSL ~/laneB-keep/qdbg0b-a)
  also gave 002007B, stopped at the return (P 35B: A 002007B, D 2, T 3, X 4, B 201B, L 25B). So the pack's files
  alone do not explain it either; what decides it is NOT VALIDATED (time since the boot, or what ran before, are
  open guesses). The last instructions before the return restore the level-1 X, P and L with IRW (005007B-005014B);
  where A's 002007B is written was not reached in the ring read so far. A second run under the debugger
  (qdbg0b-d, 2026-12-23) read the ring from MON 60 to the return: the program's registers come back on level 2 by
  `COPY SX DB; AAX 7; LRB` at 032477B-032501B, a load of a saved register block. That block is in the program's RT
  description (B there; 023337B, BAK01, from `LDA ,B 1` at 010625B), so A is SINTRAN's saved A of the program,
  written by the 60B worker. A watchpoint on that word (qdbg0b-e) did not stop, because the address space it
  watched is NOT VALIDATED. The writer and the source of 002007B / 002324B are still open; left by name, the
  time box of about 60 minutes is used up. ndmonlib today gives 002324B at the first use and 002007B after a 15B and
  a 16B, a rule this measurement does not hold up (MRVA then MRVB also had two files on the pack). What 002324B
  and 002007B are (a disc or memory address that the pack's file layout moves?) is NOT VALIDATED: the next step is
  the 0B worker in the L07 carve. Until then the two values stay as measured, each named here.

- **0B's first-use A, closed (2026-12-23, MON lane low).** Read, not measured again: 002007B is EILREG, ILLEGAL
  REGISTER NUMBER (NDInsight SINTRAN/NPL-SOURCE/NPL/5P-P2-MON60.NPL line 47), and 002324B is "PLSWAPPER: Error in
  linking the pages for SWAPPER:DSEG out of SINTRAN III's memory map" (ND-05.017.01 ND-5000 hardware maintenance
  error table; the K release notes list 2324 the same way). FRREG (function 0, 035117B) copies the register value
  only when the ND-500 system monitor's error word ZAREG is 0; otherwise 035035B-035042B go to RET5 with that word.
  So register 5 is not a register the monitor reads (EILREG), and the one boot with 002324B was the swapper's
  placing failing (it printed "> Loading Swapper" first). ndmonlib now gives 002007B at the first use too; test
  test_mon_handlers failed before. Open: other register numbers still stop by name (not measured).

## M192 - SINTRAN's last error (RERNU, RERPR, UEFLG) is not kept; 317B prints errors a program asked to keep (open, 2026-12-23)

- **What happens.** ndmonlib keeps only how the last program ended (mon_last_error_take) and the 321B
  function 3/4 bits (MonSession.ue_flags, set but never read). SINTRAN keeps more, and programs use it:
  UE-INSTALL-C01 (lane 2, lane B run queinst3, WSL ~/laneB-keep/queinst3) calls 321B function 3 with the word
  000004B before every 317B and functions 4 and 7 after it. For "CREATE-FILE UE-INSTALL-C:PROG 0" on a file
  that is there, SINTRAN printed nothing inside the 317B. The program took the code with function 7, then
  printed it itself (64B with A 000076B), followed by its own script line "^@CREATE-FILE ..." and " ^". On
  sintranx, ndmonlib's 317B prints FILE ALREADY EXISTS itself, and the program prints nothing.
- **The carve** (L07 segments in NDInsight, read without a run; RERNU = 144104B = B-74 and RERPR = 144105B = B-73
  with B 144200B; UEFLG = 145462B; FLQER = 145453B):
  - The terminal datafield (B-146) words 30-33 hold the error. At the return to the command level (S3CP
    047743B-047747B) SINTRAN copies words 30 and 31 into RERNU and RERPR, and words 32 and 33 into B-72 and
    B-71. When FLQER is not 0 it makes the same copy (050225B-050231B).
  - ERLIS, the error lister (S3ERRP 060033B), stores the code into datafield word 30 and into RERNU on one
    branch (060036B-060043B; the record whose word 1 bit 0 decides it was not carved). It skips the print
    when UEFLG bit 2 is set (060071B: the jump to 060701B passes the print routine at 060546B). 64B and 65B
    call ERLIS (their worker's link cell 17035B holds 060033B).
  - The 70B/317B body sets UEFLG bit 11B when B-103 is 1 and datafield word 17 is 077777B (the constant at
    047416B, read by `LDT 106` at 047310B), and bit 7 otherwise (047303B-047320B).
  - 321B function 3 sets the word's bits AND 17B in UEFLG and function 4 clears them. S3CP 067112B turns bit 3
    into bit 12B. S3CP 070213B and 070430B clear bits 6 and 2.
  - 321B function 7 (065747B) gives word 0 RERNU; word 1 7, 4, 6 or 5 for UEFLG bit 12B, 7, 11B or 10B,
    0 when RERNU is 0, else 2 or 3 from RERNU's high byte; word 2 RERPR; then clears RERNU, RERPR, FLQER and
    the four bits (066070B-066071B among them).
  - ESCER (042314B-042320B), the ESCAPE path: when COBST (144324B) is 0, it clears RERNU, RERPR and FLQER.
- **Built (2026-12-23).** The error lister (mon_print_error_text) keeps the code and skips the print when
  MonSession.ue_flags bit 2 is set. 70B/317B CREATE-FILE's refusals (ILLEGAL CHARACTER IN PARAMETER, NOT DECIMAL
  NUMBER, FILE ALREADY EXISTS, NOT DIRECTORY ACCESS) now go through it instead of their own print. Test
  test_ueflg_bit2_keeps_error_M192: nothing printed, function 7 gives 000076B 000003B, then 0 0 after a clean call.
- **Open, each stops by name until measured:**
  - built 2026-12-23, the refusals that print a name or a command (lane 2 as SYSTEM, nd-lang probe M2UF7 and
    lane2-commands/M2UF7.cmds, the bytes in the session log): SINTRAN's error lister prints CR LF, the text, CR LF,
    and nothing with bit 2; what the command prints around it stays. At @ with the bit: LI gave CR LF only,
    COPY-FILE "M2UFQ:DATA",QQNOSUCH:DATA gave CR LF "QQNOSUCH:DATA", QQNOSUCH gave "QQNOSUCH" CR LF; through 317B:
    nothing, CR LF "QQNOSUCH:DATA", "QQNOSUCH". AMBIGUOUS COMMAND (at @ and 70B), NO SUCH FILE NAME after a quoted
    COPY-FILE name (say_named), and a program name that is not there (at @ and 70B) now go through
    mon_print_error_text, so they also keep the code for function 7. Tests test_ueflg_bit2_refusals
    (test_command_files) and the M70 checks in test_mon_handlers. Still open, not measured with the bit, printing
    as before: say_named's other codes, AMBIGUOUS FILE NAME and NO SUCH USER NAME IN MAIN DIRECTORY after a
    program name, NO SUCH PAGE, and the DELETE-FILE quoted lines;
  - built 2026-12-23: the end of a program leaves bit 2, and the next program started clears bits 6 and 2
    (S3CP RECOVER 070430B, mon_program_load). Lane 2, nd-lang probe M2UF4: after it ended with the bit set,
    CREATE-FILE on a file there and DELETE-FILE of a missing file typed at @ printed nothing; after the next
    program was started by name, FILE ALREADY EXISTS was printed again. Measured 2026-12-23 on lane 2 as SYSTEM
    (nd-lang probes M2UF4, M2UF5, M2UF6, M2E0), the CREATE-FILE error typed at @ after each: a start from 317B by
    name (M2UF5 sets the bit, then 317B "PM2E0'"), RECOVER PM2E0 (and RECO PM2E0) and the reentrant subsystem
    BACKUP-SYSTEM-I (left with ESCAPE) each printed the error again; LIST-REENTRANT, a command that starts no
    program, and a program stopped by ESCAPE (M2UF6, USER BREAK AT 10B) left the bit, the error was not
    printed. ("RECOVER-PROGRAM" is no command name here: SINTRAN printed it in quotes.) This matches ndmonlib:
    every program load of the nd100x run library (nd100_run.c) calls mon_program_load, which clears the bit,
    and nothing else clears it. Whether a reentrant subsystem start in the hosts goes through that load is NOT
    VALIDATED;
  - who fills datafield words 30-33 at a MON 0B end: the 0B worker LEAVE is zero-filled in this image
    (mon-analysis/0B-ExitFromProgram), so it cannot be read. A lane-B write watch on word 30 is queued;
  - the words function 7 gives after the CREATE-FILE error (lane B, queued);
  - the case with no error: the carve gives word 1 0, but probe MPAD measured 0, 3, 0 twice;
  - the ERLIS branch condition; the S3RTL `,B -73` stores (040360B, 045230B, 066055B), which are RERPR only if
    that segment's B is 144200B;
  - the 129 CONNECT-TO stops of function 7 in the application runs are not this: each came after a program
    that ndmonlib had stopped by name, so there was no SINTRAN end to report;
  - INSTALL-DS-D as SYSTEM (sintranx round 54 against lane 2, nd-lang
    docs/measurements/round54-vs-lane2-2026-12-23.md): lane 2 prints "Error Message:" with DIRECTORY NOT ENTERED;
    round 54 prints NO SUCH PAGE, "Error When Starting the Installation Procedure." and an empty "Error Message:".
    Its calls are 317B (TERMINAL-MODE, SET-LOCAL-MODE, CREATE-FILE, SET-FILE-ACCESS, DELETE-FILE, COPY-FILE, a run
    of DS-XCOM) and 321B. That it is this error-word model is NOT VALIDATED; which call gives NO SUCH PAGE was not
    traced.
- **UE-RUN-C03** (USER-ENVIRONMENT, terminal type 93; MON lane low, lane 2 trace WSL ~/laneB-keep/querun2/emulator.err
  near line 10495): 317B (P 047073B) "CONNECT-FILE (USER-ENVIRONMENT)NEW-MENU-SW:NDPF  90D R" on a missing file. Lane 2
  prints nothing and returns P+1 with the registers unchanged; inside it SINTRAN gives a 261B at P 060070B (ERLIS, the
  word before the UEFLG bit-2 test at 060071B), A 000014B D 016377B T 1 X 142045B, back at P+1 with A 000240B. The same
  command typed at @ prints NO SUCH FILE NAME (~/laneB-keep/qcfue). sintranx prints NO SUCH FILE NAME from the 317B.
  Carve and test 2026-12-24: the S3ERRP bytes at 060064B-060073B are STA ,B -200; SAT 1; SAA 14; MON 261; JMP 1;
  LDA I 147 (UEFLG); BSKP ZRO 20 DA. So the trace's A 000014B and T 1 are ERLIS's own constants, not the error code,
  and the 261B sits on the way to the bit-2 test that skips the print. The trace's 321B function 3 just before (line
  10490, X 132037B) does not show the word it read, so that the word had bit 2 is read from the silence, NOT VALIDATED.
  ndmonlib already answers this case as lane 2 did: run_connect_file refuses through mon_print_error_text, which keeps
  the code and skips the print with MonSession.ue_flags bit 2. Test test_ueflg_bit2_connect_file_M192
  (test_command_files, another user's missing file through 317B): NO SUCH FILE NAME without the bit, nothing and P+1
  with it. So if sintranx still prints NO SUCH FILE NAME here, ue_flags had no bit 2 at that 317B; which round showed
  it, and with which ndmonlib pin, was not found, so the sintranx line above is NOT VALIDATED for today's pin. Probe
  queued with MON lane low (boot 5 or 6): UE-RUN-C03 on lane 2 with a memory read of the word at X at the 321B
  function 3 entry before the 317B, and of the three words 321B function 7 writes after it.
- **Not built.**

## M190 - ESCAPE after 60B 15B set the ESC restart address: SINTRAN restarts the program, not built (open, 2026-12-23)

- **What happens on lane 2.** ND-500-MON-J (HELP, EXIT at "Command:", then ESCAPE at its "ND-5000:" read) does
  not end: its MON 1B never returns, and the program goes on at 000011B, runs its start path again (34B at
  177076B with L 000013B, 312B, 33B, then 12B instead of the first start's 143B) and prints "ND-5000: " itself.
  Measured 2026-12-23 by MON lane high, on lane 2 with ND100X_GUEST_MON_TRACE=1, and with nd100x's own -B 0120143
  and -R20000 (--log=cpu:info); the application lane's run (WSL ~/app-l2/nm1, lines 10684-10734) shows the same.
  The ND-5000 makes no monitor call around the ESCAPE.
- **The mechanism** (the instruction ring, read in order): the terminal driver's ESCAPE on level 12 (007050B),
  then level 2, then level 1 in SINTRAN's ND-500 segment S3SM5 (carved 030-S3SM5, same bytes): 150240B loads SGBRK
  (166001B, N500-SYMBOLS) = 000011B; it is not 0 and BCHFL (144075B) is 0, so word 20 of the record at B-11 is
  read (000016B); not 147B, so 150341B-150344B store SGBRK-1 into the record's word 7 (the saved P). Level 2 at
  032477B loads the level-1 registers from that record (X := B+7, LRB) and level 1 goes on at 000011B. The NPL
  (5P-P2-MON60.NPL line 1899): `IF 5FUNCTION=N5RES THEN 5P1=:SGBRKADR FI`, N5RES = 15B; line 267: N5S3REL = 147,
  "ESCAPE TYPED WHEN MONITOR STARTED FROM S3.OPCOM".
- **The registers, measured** 2026-12-23 by lane B with the lane-2 debugger (WSL ~/laneB-keep/qmonj2): at the
  next level-1 stop at P 000011B, X 000337 T 000007 A 0 D 000007 L 010626 B 000515 (S not readable there). These
  equal words 051777B-052005B (X T A D L S B, S 000145) of the block at 051767B read at the break at 150354B, the
  block level 2 loads with LRB; word 051776B (P) then held 146260B. At that break X was 141430B and the S3SM5 store
  went into the record at B-11 = 165777B (word 7 = 166006B), not into this block. The block is filled from the
  record: one MOVEW at 034765B (level 1, PCR 025606) copies 50B words from 166006B (D) to 051776B (T), count in
  L (lane B 2026-12-23, debugger before and after the one instruction, WSL ~/laneB-keep/qmonjmv). The record's
  words 7-16 are then P X T A D L S B = 000011 000337 000007 000000 000007 010626 000145 000515.
- **Whose registers the record holds.** The call's input registers, from the memory watch below. ND-500-MON-J's last
  60B before the ESC is function 170B, list at 322B (GMON in ~/app-l2/nm1/emulator.err line 6338: A 322 D 7 T 7
  X 337 B 515 L 010626); the record keeps D 7, and 170B gives D back as loaded (MON lane low's probe that stores D
  alone after the call, ndmonlib 8992603), so here the record and the answer agree.
- **Who fills the record, measured** (lane B 2026-12-23, write watch on 166006B-166015B over the whole run, WSL
  ~/laneB-keep/qmonjrec; all under PCR 025606, level 1): each 60B call first clears the words (034405B), then MOVEWs
  the caller's P X T A D L S B in (034465B; for the first call 146257 307 112 272 12 010626 145 465, its GMON
  registers); the return steps P to the skip (141571B MIN ,X 7) and stores the answered A (141631B STA ,X 12). The
  second 60B (170B) did the same. Only the skip return with A 0 was seen; that the stored A is the answered A in
  general (a P+1 return, an A that is not 0) is NOT VALIDATED. Nothing else wrote the words until the ESC; then 150344B stored SGBRK-1 and
  141571B made it SGBRK. Word 004007B (RTREF in SYMBOL-1-LIST) read 023337B, not 165777B; that it is RTREF in this
  view is NOT VALIDATED, so whether the record is the RT description stays open.
- **Built.** 60B 15B keeps the address of its first parameter (MonNd500Cpu.break_addr, CPU 0). Every 60B call from
  an ND-100 program keeps X T D L B as given and A as answered (MonNd500Cpu.regs60). An ESCAPE in a 1B wait or a
  MONED read with the address set restarts the program there with those registers (MonContext.escape_to_handler,
  escape_set_d, escape_set_b), when the host sets MonContext.escape_b_host to say it applies B; otherwise it stops
  by name. S is left as the host has it. Test test_nd100_60B_break_address.
- **An ESCAPE on another terminal, measured and built** (MON lane high 2026-12-23, lane 2 with
  ND100X_GUEST_MON_TRACE=1, WSL ~/laneH-keep/m2-leak, the silent-rows lane's leak.cmds on a pack with
  (SYSTEM)PLANC-100-C:PROG put in): ND-500-MON-J on terminal 1 made 60B 15B (emulator.err line 100709) and 170B and
  stayed at "ND-5000:"; PLANC-100-C on terminal 39, HELP, then ESCAPE gave "USER BREAK AT 2176B" and @, no restart.
  So 15B keeps its terminal (MonNd500Cpu.break_terminal) and an ESCAPE on any other terminal is an ordinary break
  (test_nd100_60B_break_address). This was the sintranx round-56 rows PLANC-100-C and ID-SETLNG-1-B03 ("STACK
  OVERFLOW AT ..."). Which SINTRAN word ties the address to the terminal (S3SM5 reads word 20 of the record at
  B-11) is NOT VALIDATED.
- **Another program on the same terminal, after ND-500-MON-J's EXIT, measured and built** (MON lane high
  2026-12-23, lane 2, WSL ~/laneH-keep/m2-same): ND-500-MON-J, EXIT, PLANC-100-C, HELP, ESCAPE on terminal 1 gave
  "USER BREAK AT 2176B". The lane-2 debugger at ND-500-MON-J's MON (146256B) read the EXIT's 60B list 374B -> 410B,
  function word 000016 (16B RELES); its 170B list read back 336B -> 000170, as measured before. The address is
  SGBRK = DASEG+1, a word of the ND-500 process's data segment (5P-P2-MON60.NPL lines 157, 1899), so 16B now clears
  it with the process (test_nd100_60B_break_address).
- **Another program on the same terminal while ND-500-MON-J holds the process: does not arise** (MON lane high
  2026-12-23, lane 2, WSL ~/laneH-keep/m2-hold): at its "ND-5000:" prompt, "@PLANC-100-C" answered "NOT SINTRAN
  COMMAND OR SINTRAN COMMAND NOT LEGAL FROM THE MONITOR" and no program started; HELP, ESCAPE gave "ND-5000:" back,
  then EXIT gave @. So while the monitor holds the process, no other ND-100 program runs on its terminal, and the
  two cases above cover the terminal. Nothing to build.
- **An ESCAPE while the program computes, measured and built** (MON lane low 2026-12-23, nd-lang probe MR15E, WSL
  ~/laneB-keep/qmr15e4): 15B with its first parameter at the code word RST, then a loop with no call and A D T X
  1234 2345 3456 4567; the ESCAPE in the loop restarted the program at RST with A 0 D 6 T 3 X 4, the 15B call's
  registers (A as answered), B 002602B as before. mon_console_computing_to_handler takes it now (before a 300B
  handler, as in 1B; that order is not measured); test escape_to_handler in test_sessions.c. The host must set
  escape_b_host in its poll and check halt_requested (when it does not, the call stops by name and gives 1).
  Seen on the way: the first 15B after a boot writes its nine bytes into the second parameter, so a probe needs
  room for them there.
- **Open, each stops by name until measured:** nd100x does not yet set escape_b_host or apply escape_b (core
  lane); BCHFL not 0; the 147B case; when SGBRKADR is cleared
  (16B, the program's end, or never); an ESCAPE with both this address and a 300B handler set. Not covered: an
  ESCAPE in a 310B wait (mon_escape_handler_take there is unchanged).

## M189 - ERROR 24 with a file connected as a segment: no write-back, not measured (open, 2026-12-23)

- **What happens.** A program that ends with ERROR 24 has its files closed, the scratch file not
  (mon_nd100_error24, src/handlers/mon_0B_ExitFromProgram.c; lane 2: DMAC-1915E's APPM2:BRF was free for
  BRF-LINKER's LOAD afterwards, nd-lang application lane run dm1). There is no MonContext at that point,
  so a file connected as a segment (412B) is closed without its segment being written back to the file,
  as MON 0B and 43B do.
- **How it shows.** Each such file is named in a WARN log line, "ERROR 24: closed without writing back
  the segment it is connected as (not measured, BUGS M189)", with its host path.
- **Can it happen?** Not through ndmonlib today. Only 412B FileAsSegment connects a file as a segment
  (mapped_as_segment is set nowhere else), and 412B has no ND-100 form (metadata/calls/412B_FileAsSegment.yaml:
  calling nd100 false, nd500 true). ERROR 24 is an ND-100 program's end. So no ND-100 program reaches ERROR 24
  with such a file, and a lane-2 probe of the case cannot be written as an ND-100 MAC program. The log line
  stays so that a new way to connect a file is seen at once.
- **Open.** If a way for an ND-100 program to connect a file as a segment is found, measure on lane 2 what
  SINTRAN III does with the file at ERROR 24.

## M182 - 412B FileAsSegment from an ND-500 program: what a program reads through the segment is not measured (open, 2026-12-22)

LED-NEW (application lane, ~/app-ue logs) calls 412B with file 100B, logical segment 0 and access type 3; the answer
is segment 2 with no error. Measured on lane 2:
- segment 0 takes the lowest free segment from 1 on (nd-lang docs/measurements/nc-hello-2026-11-30.md section 4,
  probes G42A to G42C), built in nd500x (57f6143);
- access types 0, 2, 3 and 1 with segment 0 are each made with no error, on the next free segment (nd-lang probe
  M2G41, 2026-12-22);
- a segment above 37B gives 174B ILLEGAL PARAMETER with the answer cell not written, for 412B (M2G41) and for 422B
  (M2G42; LINKAGE-LOAD-H02 asks 422B for segment 400B). Built in ndmonlib before the host is asked.
Open: what a program reads through the segment for each access type (the first contents of a type 1 segment, of a
file with data under type 0). PLANC-500 has no checked way to read at a computed address; the only route found is
inline ND-500 assembler lines (), which no probe here has used yet. A C probe (NC-A06, a cast from int) would
do it but needs its own compile and link job on lane 2 (nd-lang docs/measurements/stdio-fs-2026-12-01.md).

## M181 - 164B SaveSegment from an ND-100 program is not built; DMAC-1915E's )9TSS stops on it (fixed for segment 7, 2026-12-22)

Seen on sintranx (application lane, ndmonlib aed5e22): DMAC-1915E, after `)9ASSM APPM1:MAC,,"APPM1:BRF"`,
stops at `)9TSS` on call #493, ND-100 MON 164B at P=136711B, A=136723B D=042323B T=0 X=0 L=136703B
(log ~/app-ue/logs-5/DMAC-1915E-20261222-035318-T36-1.LOG, outside the repository). The stop comes from
mon_nd100_no_form: 164B has no calling block, and `src/handlers/mon_164B_SaveSegment.c` is the generated
stub (it sets error -1). APPM1:BRF is left open, so a later LOAD APPM1 answers FILE ALREADY OPENED FOR WRITE BY YOU.

What SINTRAN III does, read in the NPL (NDInsight `SINTRAN/NPL-SOURCE/NPL/RP-P2-SEGADM.NPL`, WSEG 071537B,
the address the L07 index gives for MCTAB[164B]; no carve folder yet): GET1 takes the one parameter, the
segment number, and clears its bit 17B; 0LEGSEG (066714B) gives error 15 ILLEGAL SEGMENT NUMBER for 0, 1 or
above SGMAX, and error 16 SEGMENT NOT LOADED when the segment table entry's status word is 0 or the inhibit
bit 5INHB is set (9ERRA); a segment fixed in memory (5SPTFIXED) returns at once; else the swapping resources are
reserved (SRESER), the changed pages are written back on the segment administration level (SMWSEG), the flag word
is put back and the resources released. Nothing is returned in a register or parameter (from the NPL; not
measured).

Not known: which segment DMAC passes (the parameter cell was not read; the manual's MAC form is a list whose
first word is the address of SEGNO), and whether ndmonlib's segment model has it (the program's swap copy,
host hook nd100_swap_write, or a SEGMENTS/<n>.SEG reentrant segment, see M45). Not measured on lane 2: the
answer for DMAC's segment, and what 9ERRA's errors 15 and 16 do to a background program.

To measure: lane 2, DMAC-1915E:PROG put on the pack (it has DMAC-1915G:BPUN only), the 7-line input file of the
application lane (`)9BEG`, `% APPM1 - a loop`, `START,  JMP     START`, `)FILL`, `)9END`, `)9EOF`, `)LINE`), then
`)9ASSM APPM1:MAC,,"APPM1:BRF"` and `)9TSS`; nd100x debugger: break on the MON 164B at P=136711B, read A, the
words at A, the segment number they lead to, the registers after the call, and whether the program comes back
to @ with APPM1:BRF closed.

Measured 2026-12-22 (MON lane low, lane 2, user SYSTEM, DMAC-1915E:PROG put on a private pack copy, nd100x
debugger; nd-lang `docs/measurements/moncall-164b-dmac-lane2-2026-12-22.md`): at `)9TSS` DMAC makes two 164B
calls, at 136711B (A=136723B, D=042323B, T=0, X=0, L=136703B, the registers sintranx saw) and at 136715B
(A=136725B). The list words are 136724B and 137260B; both hold 7, so both calls save segment 7. Each came back
at P+1 with A as loaded (D as loaded after the first). The instruction words at 136711B and 136715B are 153164B
(MON 164). Not known: what segment 7 is (the program's own, or another), so which part of ndmonlib's segment
model it is. Not like sintranx in this run: the assembly before it failed (`I/O-ERROR`, `NO SUCH PAGE`; the
source file was a host text file with no parity, not the application lane's), and after the two 164B the
program stopped with `ERROR 00 AT 136723; ILLEGAL MONITOR CALL 133` (MON 133B at 136722B), back at @.
Whether that 133B answer depends on the failed assembly was not checked.
Segment 7 on lane 2 is S3DMAC, SINTRAN's own segment for DMAC (lane B, RT-LOADER LIST-SEGMENT on the base pack,
2026-12-22: S3IMAGE 2, S3CP 3, S3RTL 4, S3FS 6, S3DMAC 7, S3RTFIL 10B). So )9TSS writes SINTRAN's DMAC segment
back to disc. sintranx runs DMAC from a :PROG file and has no S3DMAC segment, so there is nothing in ndmonlib
that this call could write. How to give it a meaning is a question for Ronny (nd-lang plan page, Questions for
Ronny 32). Until then it stops by name.

Fixed for segment 7, 2026-12-22 (MON lane low; Ronny's question 32, answered through the coordinator: answer as
lane 2 did): 164B from an ND-100 program now has its calling block (A the list, word 0 the address of the segment
number; back at P+1). Segment 7 comes back at P+1 with the registers as loaded and nothing written, since sintranx
has no S3DMAC to write (src/handlers/mon_164B_SaveSegment.c; test_nd100_164B). Still open: any other segment,
and 164B from an ND-500 program, stop by name; neither was measured.

## M180 - PLACE-PROGRAM, LOOK-AT ALT-MEMORY and DUMP in a MODE job have no rows (open, 2026-12-21)

The UE installer's PATCH_SERVER (UE-INSTAL-EN-C02:COM lines 1267-1291) runs, in a MODE job:
PLACE-PROGRAM (USER-ENVIRONMENT)UE-PSERVER-C:PROG, then LOOK-AT ALT-MEMORY with <n>/<value> lines and ".", then
DUMP <file> 0 0. It does the same for UE-FUNC-C, UE-LOGIN-C and UE-RUN-C. ndmonlib has no rows for these.

Measured, typed (nd-lang docs/measurements/ue-installer-commands-lane2-2026-12-21.md section 2):
- PLACE-PROGRAM: one empty line;
- LOOK-AT ALT-MEMORY: READY:;
- 1/: "1/ 000000 ", then " 000000 " on the next line;
- ".": -END;
- DUMP "f" 0 0: made a :PROG of 1668 bytes.
What LOOK-AT expects after "<n>/" is not fully read: the second line came before any value was typed.
2026-12-26 (the coordinator, app lane): ADVENTURE-RAW also needs DUMP, to save its core image; typed in sintranx it
answers "DUMP: not in sintranx yet" (the shell's text: ndmonlib has no DUMP row). Same model needed as below.

Needed:
- a model of the placed program image of the terminal: where PLACE-PROGRAM puts it, what LOOK-AT ALT-MEMORY
  reads and changes, and what DUMP writes;
- the carves: PLACE-PROGRAM 070124B, LOOK-AT 112134B and DUMP 070646B in S3CP;
- a lane-2 run of the installer's own lines with the raw terminal bytes, and the :PROG before and after,
  compared byte by byte.

Done 2026-12-21:
- The lane-2 run (nd-lang docs/measurements/ue-installer-commands-lane2-2026-12-21.md section 5.13). The
  installer's lines 1267-1276, run in a mode job on a copy of UE-PSERVER-C02:PROG, changed 8 words:
  - file words 0 and 1 became 0 0;
  - addresses 1..6 of ALT-MEMORY are file words 200401..200406 octal, and the typed values were read as octal.
- How LOOK-AT answers each `N/` line: a blank, the old word in six octal digits, a blank, then the echo of
  the typed value. After the CR it prints a blank and the word at the next address. `.` ends it with -END.
- DUMP's carve (S3CP 070646B; B is fixed at 144200B, NDInsight command-processor/S3CP-PARSER/
  RECOVER-AND-CC.md section 2b):
  - it opens the file (MON 50) and reads two numbers;
  - it stores them at B-115 and B-114, which are 144063B and 144064B, labels BSTAR and BREST in
    SYMBOL-1-LIST: the start and the restart address;
  - it calls MON 120 with the parameter list at 145767B (label RC1PL; filled at run time, zero in the
    image), then the resident routine 013631 (state 3, the MON 120 word), then MON 43.
  - So the meaning of file words 0 and 1 (start, restart) is validated from labels plus the measured run.
  - Not read: who fills RC1PL, and so how the MON 120 block maps onto the file. The bank layout (a header
    block of 0x200 bytes, bank 1, then the alternate bank at byte 0x20200) comes from NDInsight
    SINTRAN/File-Formats/prog-fileformat.md and agrees with the measured word 200401; it is not carved.

Still needed before a build:
- a placed-program image per terminal (its two banks and the start and restart words): PLACE-PROGRAM fills
  it, LOOK-AT ALT-MEMORY changes it, DUMP writes it;
- LOOK-AT takes the lines after it as a dialogue. Like the RT LOADER (MON_COMMAND_RT_LOADER), that needs a
  new command answer, and the front ends (sintranx, nd100x) must pass the following lines to it. Those are
  other repositories, so their owners must be told;
- the carve of LOOK-AT 112134B (where ALT-MEMORY addresses go, the end at `.`) and PLACE-PROGRAM's state 1
  (013641B, "load, do not start", inferred).

## M179 - LIST-RTOPEN-FILES and RTCLOSE-FILE have no rows: ndmonlib keeps no RT file table (LIST-RTOPEN-FILES built 2026-12-22, parts open)

The UE installer's RTCLOSE_DB (UE-INSTAL-EN-C02:COM line 1497 on) lists the files RT programs hold open with
LIST-RTOPEN-FILES <file>, then closes each with RTCLOSE-FILE <n>. Measured through 70B and typed (nd-lang
ue-installer-commands-lane2-2026-12-21.md sections 1, 2 and 4.5):
- with one RT file open: CR LF, "FILE NUMBER 000100 : (PACK-ONE:SYSTEM)PMA-ERS-BUFFER:DATA;1", CR LF, CR LF;
- with none: CR LF CR LF only. To a file: the same bytes;
- RTCLOSE-FILE 100: nothing printed.
PMA-ERS-BUFFER is PROMAN's event-log file (S3IPRMA).

The carve: LIRTO (006-S3FS 124002B) walks SINTRAN's RT file table in resident memory (M2MEX). RTCLOSE-FILE is
126104B. ndmonlib has no such table: the files an RT program opens go into that program's own session table.

Not built: printing CR LF CR LF from no table would be an answer made up, not SINTRAN's list. Needed: a
decision on where the RT file table lives (which opens go into it, how sintranx's RT programs fill it), then
the carve of LIRTO and RTCLOSE-FILE and a test that fails first.

2026-12-22: the UE installer now stops here, through 317B ExecuteCommand (`LIST-RTOPEN-FILES
(SYSTEM)TEMP-FILE-36D:TEMP`, call #81 of the application lane's run, at "Type RETURN when the UE system can be
stopped"). Through 317B the command was not measured on lane 2. Also read: sintranx gives each RT program a
session record of its own and does not put it on ndmonlib's session list, so ndmonlib cannot walk the RT
programs' files today. The decision is question 31 of nd-lang docs/measurements/test-system-layout-2026-12-13.md.

2026-12-22, built after Ronny's answer to question 31 ("track each file open in ndmonlib (or sintranx), and flag
the owner type when the file is opened, RT or non-RT; then LIST-RTOPEN-FILES can list the RT ones"). Each open is
flagged when it is made (OpenFileEntry.rt_owner: the session has an RT program), and the machine-wide record of the
file (MonOpenFile, mon_system()->open_list) counts its RT opens and keeps the first one's number and path, so the
list is seen from every session. LIST-RTOPEN-FILES <file> prints the measured bytes, typed and through 70B from an
ND-100 program, to the terminal or to a file (test test_command_line rt_open_files, 9 checks failed before). Still
stopped by name: more than one RT open (not measured), LIST-RTOPEN-FILES with no output file, an RT program's ND-500
extend open (it holds no record), and RTCLOSE-FILE. Not measured: which file number SINTRAN gives an RT program's
open other than PROMAN's 100B; ndmonlib prints the number the RT program's own table gave. The UE installer's line
goes through 317B from an ND-100 program, which runs 70B's work part (mon_317B_ExecuteCommand.c); measured on lane 2 by
nd-lang probe M2RO (lane2-commands/M2RO.cmds, 2026-12-22): through 317B the same bytes as typed (PMA-ERS-BUFFER as
file 100 right after log-in, CR LF CR LF 70 s later), then P+1. From an ND-500 program not measured, no door.

## M178 - FILE-STATISTICS has no row (fixed 2026-12-21)

The UE installer's COPY_NEW_FILE gives FILE-STATISTICS <source>,<file> through 70B. ndmonlib had no row, so it
stopped as an unknown command.

**Fixed:** the row FILE-STATISTICS (typed, and the 70B door with both parameters) selects the files as LIST-FILES
does (the same parameter read, S3FS LIFIL 155476B and FILST 155500B) and prints each file's block
(`mon_file_statistics_block`, mon_file_table.c), the blocks back to back; to a file the same bytes and nothing on
the terminal. Measured on lane 2 (nd-lang docs/measurements/ue-installer-commands-lane2-2026-12-21.md section 1
case 10, the layout and 404 bytes; sections 5.12 and 5.14, six cases; sintran-commands-2026-12-02.md section 5):
- the FILE line at the left, `FILE n : (DIRECTORY:USER)NAME:TYPE;1`; every other line 11 blanks in; CR LF each;
- the type line always: the blanks, then the texts of the set bits of the type word in FILST's order (bits 0, 1,
  3, 4, 5, 2, 8; the texts read from the carve, 156247B-156365B), no blank between them; a new file has none;
- PUBLIC / FRIEND / OWN ACCESS from the access word, the letters in words, NONE for none;
- OPENED n TIMES (TIME for 1); CREATED always; OPENED FOR READ and OPENED FOR WRITE only when set;
- n PAGES , m BYTES IN FILE (PAGE, BYTE for 1);
- a file of another user the caller may not read prints nothing, also for SYSTEM (5.14: RONNY's TEST:SYMB, public
  NONE, printed nothing for SYSTEM and the whole block for RONNY).
The first open of a file with no type now makes it indexed (5.12 case 2: (INDEXED FILE) after one open for read,
then SET-TEMPORARY-FILE gave FILE TYPE ALREADY DEFINED).

Still stopped by name (not measured or not decoded):
- a file on another directory than the main one. The mask at FILST 156371B-156403B is decoded (2026-12-21): for a
  local file it calls GNFLA (050323B), which reads field 13B of the device's NAME-table entry; when bit 3 is set
  the access word is ANDed with 022451B (READ and COMMON of each tier), as GFIAC does for an open (NDInsight
  file-system-s3fs/routines/057771-GFIAC/README.md, rule 6). On lane 2 that field was 002001B for DISC-75MB-1 and
  020401B for FLOPPY-DISC-1, so bit 3 was clear on both and no mask applies there; what sets bit 3 is not known.
  What is still missing for a file on the entered floppy is the file's facts on the disc: its FILE number, its
  pages and its version. The core lane is adding the read-only side-file keys ndfs.file_number,
  ndfs.disc_pages_in_file, ndfs.next_version, ndfs.prev_version and ndfs.object_slot in sintranx (a single
  version has next = prev = its own slot, nd-lang ue-installer-commands-lane2-2026-12-21.md section 5.16). This is the UE installer's own case
  (its source is on the entered floppy) and the same open question as the user entries of a second directory
  (Ronny's a/b/c), so COPY_NEW_FILE still stops, now with this reason;
- a terminal or peripheral file (DEVICE NUMBER line, FILST 156571B);
- an indexed file whose pages are not known (M48): only a file made here with 0 pages, never opened for write
  nor edited on the host, and empty is known to hold 0 pages (ndmon.no_page_yet);
- a version other than ;1, a remote name, CREATED 0, and a user with no pages reserved and no file.

## M177 - ENTER-DIRECTORY, RENAME-FILE and LIST-USERS through 70B: the forms not measured (open, 2026-12-21)

Built from lane 2 (nd-lang probe MUE1, docs/measurements/ue-installer-commands-lane2-2026-12-21.md section 1):
ENTER-DIRECTORY <dir>,FLOPPY-DISC-1,0 (entered, nothing printed), RENAME-FILE <a> <b> (renamed, nothing printed)
and LIST-USERS ,<file> (the list to TERMINAL or a file), each back at P+1. Each of these stops by name:
- ENTER-DIRECTORY through 70B with any error answer. The UE installer handles codes 28, 32, 121 and 132 after
  it. Whether SINTRAN prints the text, as at @, or returns the code to the program was not measured. GIVE-USER-SPACE
  through 70B printed its errors (nd-lang GUS.cmds), but that is another command;
- RENAME-FILE through 70B with any error answer (the same question);
- LIST-USERS through 70B with a user name, or without an output file.

Needed: one lane-2 probe per command, giving each an error case (ENTER-DIRECTORY of a unit in use and of a
directory not on the unit; RENAME-FILE of a file not there and to a name that exists; LIST-USERS LANE2,TERMINAL).
Read A, the skip and the terminal bytes.

## M176 - SET-DEFAULT-FILE-ACCESS had no row (fixed 2026-12-21)

Fixed: lane B's runs (nd-lang docs/measurements/ue-installer-commands-lane2-2026-12-21.md sections 5.4 and 5.5)
showed that the new word lasted over a log-out and over a cold boot of the pack, and new files took it. So it
is kept per user on the pack. It is now written to the user's ndfs.default_file_access in USERS.JSON
(src/support/mon_command_line.c set_default_access, mon_config_set_default_file_access), typed and through 70B.
Still stopped by name: no parameters (its questions), more than four fields, N among other access letters.
Where SINTRAN puts it: bytes 40-41 of the user entry (lane B compared SYSTEM's entry on the pack, 04 f7 before,
02 f7 after ,N,RWAD,,; nd-lang ue-installer-commands-lane2-2026-12-21.md section 5.5), the field ndfs.default_file_access
stands for.

The entry as it was opened:


The UE installer gives SET-DEFAULT-FILE-ACCESS,N,RWAD,, (as USER-ENVIRONMENT) and SET-DEFAULT-FILE-ACCESS,,RWACD,,
(as SCRATCH) in a MODE job; ndmonlib has no row, so both stop as an unknown command.

Measured on lane 2 as SYSTEM (nd-lang tools/image/lane2-commands/SDF.cmds and probe SDFA, round 42 of
docs/measurements/test-system-layout-2026-12-13.md), with USER-STATISTICS SYSTEM after each:
- the three fields are public, friend and own. An empty field leaves that one as it was. N is none. Letters
  are R W A C D in any combination. ,N,RWAD,, gave PUBLIC NONE and FRIEND READ, WRITE, APPEND, DIRECTORY;
- a fourth field (UTILITY) did not change UTILITY, and the own field went to SYSTEM;
- X,,, and ,,,NOSUCHU printed CR LF, ILLEGAL CHARACTER IN PARAMETER, CR LF;
- typed, it printed nothing; through 70B (,R,RW,,) it printed nothing too, back at P+1 with A D T X as they
  were loaded;
- with no parameters it asks PUBLIC ACCESS (R,W,A,C,D IN COMBINATIONS OR N):.

The carve (NDInsight 006-S3FS): SDFIA 157247B parses the three fields with CLPAR. It calls RUSER and WUSER (the
user entry) only on the SET-INITIAL-FILE-ACCESS path (SIFIA 157245B, which takes a user name). For
SET-DEFAULT-FILE-ACCESS it reads the old word through pointer 65 and writes the new one through pointer 24 and
PUT1L (T=44). Which word that is (this log-in only, or the user entry later) is NOT VALIDATED.
USER-STATISTICS in the same log-in showed the new value.

Not built: if the word were written into USERS.JSON's ndfs.default_file_access and SINTRAN keeps it for the
log-in only, every later log-in would get the wrong default.

Needed: the word behind SDFIA's pointers 24 and 65 and the PUT1L target, from the resident carve. Or a lane-2
run that logs out and back in after SET-DEFAULT-FILE-ACCESS, then reads USER-STATISTICS and a new file's
access. Then a test that fails first.

## M175 - USER-STATISTICS through 70B: the cases not measured (open, 2026-12-21)

Built from lane 2 (nd-lang tools/image/lane2-commands/UST1.cmds): one block per user from the user entry in
USERS.JSON, to TERMINAL or an output file (src/support/mon_command_line.c user_statistics_from_program). Each of
these stops by name:
- no parameters: lane 2 asked USER NAME:; what follows (the second question, the answers) was not measured;
- the users of an entered directory other than the main one (DIR:NAME naming it, or a bare name, :NAME or an
  empty name while it is also a default directory): only the main directory's entries are in USERS.JSON. Lane 2
  (nd-lang UST2.cmds, UST3.cmds, the UE floppy entered) printed them as "USER 0 : 210518C03-SW-01D:FLOPPY-USER"
  with no DEFAULT ... ACCESS lines; USEST (145376B, 006-S3FS) prints those lines only when word 0 bit 14 of the
  user's directory entry is set (GDIRT at 145746B, BSKP ONE 160 DA at 145751B). That the bit means "main
  directory" is a GUESS, NOT VALIDATED: lane 2 printed them for PACK-ONE (main and default) and not for the floppy
  as default or not default, and SET-MAIN-DIRECTORY of the floppy gave ILLEGAL DEVICE TYPE;
- an ambiguous directory name, and a directory name not entered with output to a file (to TERMINAL: nothing);
- the start of a name that fits more than one user (SINTRAN may list them all; not measured);
- a user whose entry values (dates, pages, default access, object blocks) are not in USERS.JSON;
- an output unit that is a terminal name other than TERMINAL.
With two directories entered (built 2026-12-21, UST2.cmds): a bare name, :NAME, PACK-ONE:NAME and an empty name
read the main directory; a directory name not entered prints nothing. DIRECTORY-STATISTICS with two entered: a
full name of the main directory prints its block; no name (lane 2 printed every directory, the floppy's without
a "(... DIRECTORY)" line unless it was a default one) and another directory stop by name, their counts not kept.
Typed at the @ prompt: built 2026-12-26 (MON lane high's MHR15, MON lane low's boots 129 and 185, lane 2, SYSTEM;
test test_command_files, 8 checks failed first): the 70B text; DIRECTORY NAME: and OUTPUT FILE: asked; TERM is the
terminal; LINE-PRINTER NO SUCH LOGICAL UNIT; a name of 17 characters TOO LONG PARAMETER; a name no directory starts
with, to a file, leaves CR LF CR LF in it (even parity). Through 70B the last three still stop by name (not measured
there), and an empty output file at the prompt stops by name.

## M174 - DIRECTORY-STATISTICS: sintranx's own emulated counts for a folder root, not SINTRAN's bit-file counts (open, 2026-12-21)

What SINTRAN III does (DIRST 141531B, L07 S3FS, carved in NDInsight `tools/sintran-segment-carver/versions/L-VSX-500/re/file-system-s3fs/routines/141531-DIRST/`; lane 2, nd-lang `docs/measurements/test-system-layout-2026-12-13.md` rounds 29 to 33): UNRESERVED is the count the directory keeps (field 23B), UNUSED the 0 bits of the bit file over pages 0 to size-1, OUT OF the directory's size, the largest area the longest run of 0 bits. Lane 2's pack: 4986, 19381 (DST2; 19371 in the DSTA run), 36945, 11756.

What ndmonlib does (built 2026-12-21, `dirstat_from_program` in `src/support/mon_command_line.c`): a folder root has no bit file and no kept count, so the numbers are sintranx's OWN EMULATED counts for a folder root, the owner's decision 2026-12-21 (no page store; real page tracking belongs only to NDFS disc and floppy images): OUT OF the size the host sets for the root (`MonDirectoryInfo.size_pages`), UNRESERVED that size less every user's reserved pages less 7, UNUSED that size less every user's used pages less 7, the largest area = UNUSED. The 7 are the directory's own pages by the carve: page 0, the bit file (3 pages for 36945), the user file's index and data page, the object file's index page. Each count is kept to 0 .. the size; the size is at most 2^30 - 1 (`MON_DIRECTORY_MAX_PAGES`). GetNameEntry (245B) gives the same size in its capacity words. The text, the two questions and the output file are lane 2's.

Not the same as SINTRAN: with lane 2's users and their counts the formula gives UNUSED 19432, where the bit file gave 19381 (DST2) and 19371 (DSTA); the lane-2 pack's users are not charged for every used page (see the plan page, round 33), and what makes up the whole difference is not read. The largest area on a disc is smaller than UNUSED.

A directory on a SINTRAN disc image (floppy or SCSI hard disc): built 2026-12-26 with the counts the host reads from
the image itself (the owner's decision 2026-12-26; `MonDirectoryInfo.has_disc_counts`, `pages_unreserved`,
`pages_unused`, `largest_free_area`, with `size_pages`). Lane 2, MON lane low's boot 129: every directory one block
after the other, the floppy (neither main nor default) with no "(MAIN AND DEFAULT DIRECTORY)" line; a name fitting
several prints each (boot 151). Test test_command_files (3 checks failed first). The host side (sintranx reading the
image) is the core lane's.

Still stops by name: no size set for the root (sintranx must read one from `PACK.json` and refuse one above 2^30 - 1 when the root is read: core lane), a user without page counts in USERS.JSON, a disc directory whose counts the host does not give, a directory that is main and not default or default and not main (its heading line not measured), a folder root with an index above 7, a unit above 7, counts from the host that do not fit the size, an answer to only one question. NOT READ in the carve: DIRST's own parameter reading and error exits; which segment is mapped at DPT10 010034B while DIRST prints; whether MDDEC prints signed.

## M173 - 65B ErrorMessage: the error device's report, built for an ND-100 program on terminal 1; the rest not measured (open, 2026-12-20)

Measured on lane 2 (new-planc `docs/measurements/p2-3-to-p2-7-lane2-2026-12-20.md`, P2-4, and lane B probes QERB,
QERC, QERD for 46B, 366B, 260B): after the program's text and the command loop's `@`, the error device gets CR LF,
`ERROR   * 15B:35B * <date> * BAKnn.<return address>B` and three lines indented 10: `SINTRAN III Runtime System`,
`File-system error`, and the error's text from SINTRAN's error descriptor file (SYSTEM)ER-S3WD-DESC-D:EDAT, not
the terminal's text (366B: `Program is active`, the terminal says `TERMINAL IS ACTIVE`). An empty text gives the
code in octal (10066B). Built: mon_65B_ErrorMessage.c leaves the block for the host (mon_error_report_take) to
print after its `@`; the texts are the descriptor file's (read from archive floppy 250305M05-XX-03D).

Open, each stops by name:
- an error device other than 1 (SET-ERROR-DEVICE). Not open: a program on another terminal, measured for 65B
  itself on 2026-12-21 (new-planc Q65T.cmds, probe QERB on terminal 39): that terminal gets only the program's
  text and `@`; the block, naming BAK02, goes to the console, as OTH5 showed for 105B. Built that way.
- an RT program, a batch job (BCH01 was named on the page, no block measured here);
- a code with no entry in the descriptor file (1, 2, 6, 7, 10B-21B), a code above 377B that has a text;
- whether `ERROR` is padded to a fixed width (FATAL and INFO were seen in other blocks);
- 65B from an ND-500 program writes no block: none was measured.
- The hosts: sintranx prints the block on the console after the program (shell.c, sx_session_take_mon_report);
  nd100x does not print it yet.
- Built 2026-12-22: the block for ERROR 14 OUTSIDE SEGMENT BOUNDS after 205B (mon_nd100_page_fault): 15B:16B,
  BAKnn.<the fault's address>B, Outside segment bounds, Page number...........100B (new-planc
  error-device-report-faults-lane2-2026-12-11.md section 3, ERDB; DEBUGGER-F01:BPUN the same on lane 2, M2DBU).
  For an RT program, a program with no background program or another error device it stops by name.

## M172 - Background termination commands: the cases not measured (open, 2026-12-20)

DEFINE-TERMINATION-HANDLING B, NEXT-TERMINATION-COMMAND, ENABLE-TERMINATION-HANDLING B and MON 206B keep the
commands and the user-break and fatal-error flags (MonSystem.term_commands, MonSession.bg_term). Measured on lane 2
(nd-lang docs/measurements/termination-handling-lane2-2026-12-20.md sections 5 and 7):
- a MODE job that reached the end of its file with both flags on ran the commands on the terminal after its last
  line, every time, also when a program had started the job through 70B (the UE installer's case);
- ESCAPE with the user-break flag on ran them straight after `USER BREAK AT nB`, with no CR LF;
- a normal end (MON 0) of a later program ran nothing.
Built: mon_mode_end and mon_end_program_user_break make them wait, mon_mode_termination_next gives them one by one,
and mon_mode_shell_next gives them after the last job. sintranx runs them after a job and after a user break
(sintranx 24502fe); the nd100x shell takes them as job lines also after a user break with no job (nd100x 4295c33).
Open:
- not measured, so stopped by name: a job's end with only one flag on; also whether running them turns a flag
  off, a fatal error (the F flag), DISABLE-TERMINATION-HANDLING answered U or F (B, asks
  `USER-BREAK OR FATAL-ERROR? `, and a wrong answer gives ILLEGAL PARAMETER: TRM3), the 70B forms with commands
  defined.
- Built 2026-12-22: DISABLE-TERMINATION-HANDLING,B,,, through 70B or 317B from an ND-100 program, the UE installer's
  line (nd-lang probe M2DTH, lane 2, SYSTEM): NO TERMINATION DEFINED! with nothing defined, and with a command
  defined the two DISABLED lines and both flags cleared. Other 70B forms of DISABLE still stop by name.

## M171 - The time queue: what SINTRAN does when a due program cannot be started, the tie order, ABSET, and the MON form of the time calls (open, 2026-12-19; HOLD built 2026-12-20)

The time queue is built (`src/support/mon_timeq.c`, owner decision 2026-12-19; nd-lang
`docs/time-manager-host-time-2026-12-19.md` sections 4b-4c). SET, INTV, CLADJ, PRIOR and ABORT at the @ prompt use
it, as lane 2 run TQ2 measured them. Not known, so not built:

- **A due program that cannot be started** (it runs already, or the host runs no RT programs): SINTRAN's RTENT on
  an active program is not measured. `mon_timeq_tick` leaves the program out of the queue, clears its interval and
  keeps the reason (`mon_timeq_failure`); nothing stops by name, because the tick has no calling program. Measure
  an INTV program that runs longer than its interval, then build it.
- **Two programs due on the same tick:** first in, first out here. On lane 2 (run TQ4, RT probe TQC) the higher
  priority one ran first whichever was SET first; on one CPU that is priority, so SINTRAN's start order itself is
  still not seen.
- **ABSET (102B)**: measured from an RT program (TQ4: the program is in the queue with the ABSET mark, and CLADJ
  60,2 started it at once); not built (the ABSET command has no row).
- **The MON calls 101B, 102B, 103B, 106B, 110B from a program:** still stubs. From a background program 101B is
  an illegal monitor call (TQ3). From an RT program 101B, 102B, 103B, 105B and 110B were measured (TQ4, nd-lang
  `docs/time-manager-host-time-2026-12-19.md` section 4e); 106B is not.
- **LIST-TIME-QUEUE:** SINTRAN also lists its own periodic programs (RTSLI, TIMRT, MTSERV, BOPCOM, PROMAN, NKNAME,
  BPTMP, NKSERV, XMFIDO); none of those runs in ndmonlib, so the list would differ. A background program that
  waits is listed by its background RT name (BAK02 for terminal 39; nd-lang run TQ6). Built 2026-12-20 from the
  raw bytes of run TQ6 (CR LF, each name and CR LF in due order, CR LF). Not measured, so they stop by name: a
  parameter, more than 16 names (the manual's columns), and a waiting background program with no background
  description. An empty queue also stops by name (2026-12-26): it was never seen, because real SINTRAN always
  lists its nine (lane 2 boot 197 lists all nine, one per line); before, two empty lines were printed. Whether
  ndmonlib should list SINTRAN's own programs is a question for the owner (plan Q121).
- **HOLD in the queue: ANSWERED and BUILT 2026-12-20.** The owner chose one "wait until tick N" entry
  (`mon_timeq_hold_begin`). 104B (RT and background), 267B and the HOLD command wait in it, and the tick ends
  them. Where the host gives no tick (nd100x, nd500x shell mode), the waiting call steps the queue from the host
  clock itself (`mon_timeq_step_host`). Lane 2 run TQ6 showed SINTRAN lists a background program during 104B,
  267B and the HOLD command. A run that ends while it waits, also one the host stops, leaves the queue (FIXED
  2026-12-20): an ND-100 background program at mon_terminal_program_end (every end of an ND-100 run), an RT
  program at mon_rt_run_ended, and any wait left when the session's next program starts (mon_program_load; the
  ND-500 run library has no end call, so an ND-500 program's wait stays listed until then).

## M169 - 143B ExecutionInfo in batch and MODE jobs; the file numbers of a batch job: FIXED (2026-12-19)

Measured on lane 2 (nd-lang probe MEXA and @LIST-OPEN-FILES in batch jobs,
`docs/measurements/execution-info-kinds-lane2-2026-12-19.md` sections 1, 4 and 7): T is the file the job reads its
commands from and D the file its output goes to (the terminal's number for the terminal); A 2 in a MODE job at a
terminal, 1 in a batch job and in a MODE inside it. In a batch job 100B is the batch process's own scratch file
(SCRATCH)SCRATCH35:DATA for process 1, SCRATCH36 for process 2, then 101B the batch-input file and 102B the output.
Built: mon_batch.c opens that scratch file, then keeps the batch-input file open while its text is kept, then
opens the output. Not known: why the scratch numbers start at 35 (measured for processes 1 and 2 only). Not
measured: the ND-500 forms.

## M168 - 60B N500M function 170B from an ND-100 program (built for the measured machine, 2026-12-18)

ND-500/5000 MONITOR J04 ((SYSTEM)ND-500-MON-J:PROG) makes 15B, then 170B, then (after EXIT) 16B. Function 170B
is not in the manual's function list (NDInsight `60B_N500M_Functions.md`). Its list, read from a memory dump of the
program at the call on lane 2: the function, two words (0, 3), two words (000047B, 027063B), then the word 177777B;
A the list, D 7, T 7. Probe nd-lang `tools/image/nd100-probes/MRVJ.MAC` (the same list, run after MRVH in the same
boot; nd-lang `docs/measurements/xmsg-200b-plan-2026-12-18.md` section 13): P+2, A 0, D 0, T and X as loaded; the
first parameter stayed (0, 3), the second became (000070B, 027232B).

- **What it is (2026-12-18):** `5P-P2-MON60.NPL` FGCPUTYPE: "READ ND-500 CPU-TYPE AND MIC.VERSION"; SINTRAN stores
  the ND-500's two answer double words into parameter 1 (CPU type) and parameter 2 (microprogram version). The low
  word 027232B = 11930 is word 7 of control-store cell 0 of `CONT-STORE-5000:DATA` (see M167).
- **Not known:** the high word 000070B of the version, and the CPU type (the probe passed 0, 3 and got 0, 3 back,
  so whether it was written is not seen). NOT VALIDATED: any reading of them.
- **Before the build:** 170B stopped by name naming this entry.
- **Next:** read the ND-500 monitor's use of the value, or SINTRAN's 60B worker for 170B (NDInsight carve
  `mon-analysis/60B-N500M/`).

- **Built (2026-12-18):** lane 2 probe MRVK, both parameters set to 125252B first: skip, A 0, D 0, the CPU type
  written 0 3 and the version 000070B 027232B. ndmonlib answers that on the ND-500 setting 5800 / 11930 (the version's
  low word from the setting); any other setting stops by name, since what 3 and 070B stand for is not known.
- MRVK's first 15B came back P+1 with A and D 002011B (EILFUNC, "ILLEGAL FUNCTION CODE IN MON 60") because the
  probe passed A = 0, not its list (the trace shows `[GMON 60B] ... A=000000` for that call, in MRVK and in a copy
  MRVL; a fault of the probe's own literal, not of SINTRAN): SINTRAN read the function from address 0. MRVK's other
  three calls had their lists. Not a monitor-call fault.
- A 170B made as the first ND-500 use after the boot (MRVJ run first, 2026-12-18) wrote CPU type 0 3 and version
  0 0; after the start (MRVK, MRVL in the same boot) 000070B 11930. ndmonlib answers the later form; the started
  state is not used for 170B (NOT VALIDATED whether the 0 0 is the ND-500 start still going on).

## M167 - 60B N500M function 23B (read the ND-500 control store) from an ND-100 program (built as Ronny decided, 2026-12-18)

SYSTEM CONFIGURATION A00 ((SYSTEM)SYSTEM-CONFIG:PROG, run at the SYSTEM log-in of the test system) makes, at its
P=036727: 15B, 23B at control-store address 0, 23B at 7777B, 25B, 16B. Each 23B list: the function, the address as
two words, the word count as two words (0, 11B), a data area. Measured on lane 2 (nd-lang probes
`tools/image/nd100-probes/MRVH.MAC`, `MRVI.MAC`, and memory dumps of the program at each 60B; nd-lang
`docs/measurements/xmsg-200b-plan-2026-12-18.md` section 12):

- **First probe run after the boot** (its 15B was the first ND-500 use; another program's 60B calls at P=146257
  came just before and just after it in the trace): P+1, A and D 002034B, the data area untouched. That
  002034B comes from the ND-500 start still going on is NOT VALIDATED.
- **Later in the same boot:** P+2, A 0, D 0, T and X as loaded, nine words in the data area - the words of the
  lane-2 ND-5000's control store as nd100x holds them. Address 7777B read the same in the probe and in
  SYSTEM-CONFIG; address 0 did not (probe 150000 000000 053260 130000 0 0 030470 0 0, SYSTEM-CONFIG
  000000 000000 000001 100000 0 0 014517 027232 0). Why address 0 differs is NOT VALIDATED.
- On lane 2 SYSTEM-CONFIG then printed "No ND500 family !" and "Local CPU......: Illigal !!". How it gets there
  from the words is not read.
- **Before the decision:** 23B stopped by name naming this entry. sintranx runs ND-500 programs on nd500x, which has no
  control store, so there are no words to give; copying lane 2's words would copy output, not the mechanism.
- **Ronny, 2026-12-18:** no control-store load is modelled; answer AS IF the microcode is already loaded.
- **What the words are (2026-12-18, nd-lang `xmsg-200b-plan-2026-12-18.md` section 14):** the control store is the
  file SINTRAN loads, `(SYSTEM)CONT-STORE-5000:DATA` on the lane-2 pack (262144 bytes; `LOAD-MODE:BATC` runs
  ND-500-MON-J `LOAD-CONTROL-STORE` at the boot). Cell n is file words 8n to 8n+7 (16384 cells of 128 bits): the
  nine words SYSTEM-CONFIG read at cells 0 and 7777B are those eight words and a 0. Word 7 of cell 0 is 027232B =
  11930, a microprogram version of the ND-5800 family (ND-895061 lists 11929 and 11931).
- **What SYSTEM-CONFIG checks:** word 6 of the nine, masked with 037777B: from cell 0 against 10300-10799 (the
  ND-500 series I microprogram numbers of ND-895030), from cell 7777B against 15000-15399 (ND-530 to ND-580).
  Neither matches the ND-5000 file, so "No ND500 family !" is what this microcode gives. A 23B answered P+1 with
  002034B is checked by name in the program: 002034B is EUSRON, "OTHER USER(S) ALREADY LOGGED ON N500"
  (`5P-P2-MON60.NPL`) - on lane 2, ND-500-MON-J was running the boot's LOAD-CONTROL-STORE at the time (its 60B
  calls are the P=146257 ones).
- **Before the decision (not built then):** the sintranx test root has no control-store file, and SINTRAN's choice of the file
  (LOAD-CONTROL-STORE with no name) was not read. Building needs the file on the root (or named in the machine
  setting) and the handler reading cell n through the file layer.
- MRVI read different words at "cell 0" (they equal cell 012454B's first four words); why is NOT VALIDATED.
- 25B (the program's next call) is not measured.

- **Built (Ronny 2026-12-18, "high level, version only"):** the ND-500 machine setting
  (`mon_config_set_nd500_machine`: model and microprogram number, default ND-5800 and 11930; sintranx's file
  SINTRANX/settings/ND500.json is the host's to read) answers 23B at cells 0 and 7777B, nine words: P+2, A 0, D 0, word
  6 of the area = the microprogram number, no other word written. Any other cell or count stops by name. 25B at
  start address 0 (SYSTEM-CONFIG's): P+2, A 0, D 0, nothing written (probe MRVK); other addresses stop by name.
  Test `n500_setting_checks` in test_mon_handlers.c (failed first). SYSTEM-CONFIG then gives "No ND500 family !"
  as on lane 2, since 11930 is in neither of its ranges.
- **Left open:** in the real ND-5800 file, word 6 of cell 0 is 014517B and 11930 is word 7; the setting puts the
  number where the program reads it, by decision. The 9-word area's other words are not written, unlike SINTRAN.

## M166 - test rt_loader failed once in a parallel ctest run, cause not found (open, 2026-12-18)

Seen once: `ctest -j8` in `build/` on commit a516c9f's tree (the object-block change, which does not touch the RT
loader) reported `45 - rt_loader (Failed)`. The failure output was not kept (the run was without
`--output-on-failure`), so which check failed is not known. Afterwards rt_loader passed alone, in 3 runs of
`ctest -j8` and in 6 runs of `ctest -j16 --output-on-failure`; CI (Tests) passed on a516c9f. What is known about
rt_loader's files: `main` works in its own mkdtemp root (`/tmp/ndmon-rtl-main-XXXXXX`) and the two tests with their
own root restore the old one, so a shared folder is NOT the explanation by reading the code, but nothing was measured.
Not known: which check, and whether another test running at the same moment (a shared host path, the RT store under
a root's `SINTRANX/RT-LOADER`, the clock) is involved. Next: run `ctest -j16 --output-on-failure --repeat until-fail:50
-R rt_loader` together with the whole suite and keep the output of the first failure.

## M165 - IDB-XREF prints its XMSG status as a 0 byte where lane 2 printed 2 (closed, 2026-12-18: the floating-point size, not a MON call)

IDB-XREF now runs to its end on sintranx (XSNAM A-XREF-OUT and XSLET to A-DBSERV-IN, both with a length field
that counts the whole letter, built from nd-lang probes MXTA and MXTB). It prints `Error when connecting to DBSERV
input port` and `" A-DBSERV-IN ", status is  `, then writes a 0 byte (2B, A 0) where lane 2 wrote `2`
(nd-lang docs/measurements/200b-xmsg-rows-lane2-2026-12-17.md), then `--- PROGRAM TERMINATES ----`. The XSLET came
back the same on both: the whole 60 bytes, byte 1 = 041B (XRUKS), XFRCV T 2 X 74B (MXTB). Where the program takes
the digit from is not traced; the first call that answers differently is not known. Measured again 2026-12-18 on a copy
of today's lane-2 pack (XMSG started, IDB-XREF put on it) with ND100X_GUEST_MON_TRACE, four runs: it prints `2`
every time. Compared call by call with a sintranx run (MON-LOG): the same calls in the same order, no other MON call
between the last XFREL and the output, the XSLET written back the same (byte 1 = 041B, XRUKS), XFRCV T 2 X 74B on
both. The only answers that differ are the message number (161616B / 161610B), the program's port (XFOPN: 11B on lane
2, 1 on sintranx) and XFRCV's A, the hashed magic number (lane 2 022217B, 022264B, 022335B, 022332B - port 9, the
random part changing; sintranx 020300B). So the digit comes from one of those three (or from the program's own
memory). NOT VALIDATED which: bits 9-11 of XFRCV's A are 2 on every lane-2 run and 0 on sintranx, which fits, but
the code that makes the digit has not been read and lane 2 always gave port 9, so the port was never varied.

Settled 2026-12-18. Memory dumps of the program (ND100X_GUEST_MON_DUMP) at the second XFREL and at the OutByte of
the digit, lane 2 against sintranx: at XFREL only the message number, the port and XFRCV's A differ; at the digit
the text buffers hold `2` (062B) on lane 2 and 0 on sintranx, while no variable of the program differs. So the
answers of the monitor calls are not the cause. The program turns the number into text with floating-point
instructions (NLZ, FDV, DNZ are in it). Run on sintranx with SINTRANX/settings/ND100.json: cpu 120 fpu 32 prints
`2`, cpu 100 fpu 32 prints `2`, cpu 120 fpu 48 prints the 0 byte. IDB-XREF is built for the 32-bit floating
point of the lane-2 machine (ND5000.ini, fpp 32); the test root runs it on the default 48 bits. Nothing to build in
ndmonlib; which floating-point size the test root should have is the test-system lane's setting.

## M164 - 135B WaitForRestart: the registers after the call, and every other restart, are not measured (open, 2026-12-18)

Built from nd-lang probes XWRT and XWSN on lane 2 (docs/measurements/xmsg-200b-plan-2026-12-18.md section 6): an RT
program that armed its one XMSG port with XFGST+XFWAK waits in 135B, and a letter by name to that port makes the call
come back at P+1. Tests test_calling test_200B_xfgst_wake_rt (failed before). Not measured, so stopped by name or left:
(a) the registers after the call (XWRT printed none; they are left as they were); (b) a restart by StartRTProgram, @RT
or a timer; (c) a message sent straight to the port (XFSND) or a letter that came before the 135B (the manual says the
program restarts at once if its restart flag is set); (d) XFGST+XFWAK of an RT program with more than one port open;
(e) 135B from a background or ND-500 program. LIST-RT-DESCRIPTION does not show RTWT yet.

## M163 - 200B XSCRS with seats and no parameter 3: one earlier lane-2 run is not explained (open, 2026-12-18)

XSCRS with parameter 2 (the seats) and no parameter 3 (NOTIS-DS DSBS, 2 seats for *BASERVER; DSDS, 25 for *DSSERVER)
is built from nd-lang probes MXSA and MXSB on lane 2 (2026-12-18, docs/measurements/xmsg-200b-plan-2026-12-18.md
section 5): XRSOK, and the name takes as many letters as parameter 2 says; the rest come back XRBUS. Test test_xmsg
test_xrout_xscrs (failed before). Not explained: round 4's probe MXRG made *XFTI with 16 seats and no parameter 3
after two other names, and its one letter came back with byte 1 as sent (0101B, not XRBUS)
(xmsg-round4-lane2-2026-12-14.md). This library would deliver that letter. What made the difference in MXRG
(the other names, the order, the port that sent the XSCRS) is not measured.

## M162 - A user break left the program's files open (fixed for ND-100 breaks in a monitor call; rest open, 2026-12-18)

SINTRAN III closes a program's files when ESCAPE breaks it: lane 2, ND-100, nd-lang probe MPEH (OPEN T 3 as 101B,
ESCAPE while it waited in MON 1B: USER BREAK AT 20B) and UE-MEMAIN-C03 (OPEN T 3 of DDBTABLES-E:VTM, ESCAPE in 1B):
LIST-OPEN-FILES at @ then listed only the scratch file (nd-lang docs/measurements/215b-lane2-2026-12-17.md). Probe
MPEI (the same open, then MON 0 without CLOSE) gave the same list, as mon_end_program already does. This library
left the files open after a break, so in the sintranx test system UE-MEMAIN-C03 left DDBTABLES-E:VTM open on its
terminal and two later rows stopped at 215B of that open file. Fixed: mon_end_program_user_break (mon_file_table.c),
used by 1B, 310B, 503B and 104B, closes an ND-100 program's files but the scratch file. Test test_sessions
(escape_break: failed before). Still open, not measured: (a) an ND-500 program's files at a user break (left as
before); (b) a break outside a monitor call (ESCAPE while the program computes): the front ends end that run
(sintranx src/subsys/nd100/nd100.c poll_break, nd100x nd100_run.c) and do not call into ndmonlib, so its files stay
open; once the pin moves they can call mon_end_program_user_break's file part; (c) whether SINTRAN III closes the
files at the break itself or on the way back to @ (the terminal cannot tell them apart).

## M160 - UNFIX and 322B did not know SINTRAN III's own segment names (fixed 2026-12-17)

UNFIX S3CP printed nothing on lane 2, but ILLEGAL SEGMENT NAME here, and MON 322B gave A 177777B for such names.
Fixed: the 87 names LIST-SEGMENT-NAMES printed on lane 2 (SINTRAN III VSX/500 L; nd-lang
test-content-lane2-2026-12-17.md section 7) are data in mon_segments.c and mon_segment_number_sixbit finds them.
Test test_rt_loader (unfix: failed 5 checks before).

## M159 - MULTI-FUNCTION prints other Computer and Instruction set lines than lane 2: the machine differs (open, 2026-12-17)

With `(SYSTEM)SINTRAN:DATA` in the root, MULTI-FUNCTION in sintranx prints `Computer : ND-100 with 48 bit
floating point arithmetic` and `Instruction set : Commercial extended with "micro-segadm" (CX)`; lane 2 prints
`Computer : Commercial extended with "micro-segadm" (CX)` and `Instruction set : Sintran-III VSX-500`. Every MON
answer the program gets is the same (262B gives lane 2's 12 words; SINTRAN:DATA is the same file). Measured on
lane 2 with the machine changed (nd-lang test-content-lane2-2026-12-17.md section 5): ND-120/CX with the 32-bit
floating point unit (lane 2 as it is) gives lane 2's lines; ND-120/CX with the 48-bit unit gives `Computer :
Commercial extended (CE)`; ND-100/CX with the 48-bit unit gives exactly sintranx's lines. So the cause is the
machine nd100x's run-one-program library starts (ND-100/CX, 48-bit; src/ndmon/nd100_run_machine.c), which does
not match the ND-120 that 262B describes. Not ndmonlib's to change; which machine to use is question 26 on the
nd-lang plan page.

## M161 - MON 33B AltPageTable from an RT program: the page table it names (built in nd100x 638ca77; open until sintranx carries it, 2026-12-17)

The manual (ND-860228.2 page 76, metadata/calls/33B_ALTPAGETABLE.yaml): "RT programs may use any page table.
Background programs will get page table 2." nd100x gave page table 2 to RT programs too, so DSDS and DSBS of
DS-LOAD-SW-D04 (segment one on page table 2, RF; segment two on page table 1), which call MON 33B with page table 1,
stored into segment one and ended at a protect violation. Measured on lane 2 with probe PTA (nd-lang
docs/measurements/test-content-lane2-2026-12-17.md section 11): for an RT program 33B sets the alternative page table
to the one in its parameter, the list read through the alternative table as it is at the call; it leaves status bit
0 alone (0 at the RT start); LIST-RT-DESCRIPTION then shows it as ACTUAL APIT. Built in nd100x 638ca77
(ndmon_alt_page_table; page tables other than 1 and 2 stop by name, not measured), test test_run_end
rt_alt_page_table. With it DSDS and DSBS run on to their first output line, where they stop by name: OutByte (2B)
of device 1 from an RT program with nobody logged in on the console (not measured; on lane 2 DSDS printed on the
console, where SYSTEM was logged in). That stop is gone: probe DEV1L on lane 2 (section 12 of the same document)
wrote device 1 of an RT program on the console with nobody logged in, skip return, A kept, and 2B now does so. Stays
open until the core lane carries nd100x 638ca77 into sintranx.

## M158 - RT LOADER: segment names in small letters and UNFIX stop (UE-LOAD-NO); RT of a program with a segment two built (open, 2026-12-17)

Built from lane 2 (nd-lang docs/measurements/test-content-lane2-2026-12-17.md section 4): `SET-PAGE-TABLE 2` gives
the segments made after it page table 2 (WRITE-SEGMENT PIT 2, LIST-SEGMENT FIRST PAGE 200B) until `SET-PAGE-TABLE 1`
or END-LOAD; protection bits RF (no write permit) and NP; READ-BINARY with no segment onto the load operation's one
segment; 0 bytes after a BPUN's sum; CHANGE-RT-DESCRIPTION with segment two and alternative page table 1. Test
test_rt_loader (page_table_two, read_binary_no_segment; failed before). `(NOTIS)DS-LOAD-SW-D04:MODE` now runs to
its end in sintranx. Still open, each stops by name:
- `(SYSTEM)UE-LOAD-NO:MODE` (UEMUNO for UE-MEMAIN-NO-B01): with UE-PSERVER-B00 and the other B files (in the test
  lane's ARCHIVE/SYSTEM-2026-12-09) in USER-ENVIRONMENT it runs through READ-PROGFILE and END-LOAD, and stops at
  `write-segment ueseg,,,`: WRITE-SEGMENT prints the segment's page in SINTRAN's segment file (MASS ADDR.), which is
  not kept here (see the RT loader state question, nd-lang plan page question 27). READ-PROGFILE of a two-bank :PROG
  is built (section 9 of the same document).
- READ-BINARY of a block that ends in the last 1K page (DS-DDSEG-D04, 0 to 177535B) onto a NEW-SEGMENT segment (not NEW-BACKGROUND-SEGMENT): lane 2
  answered `SE; VIRTUAL ADDRESS AREA IS FULL SEGMENT: 132`, after which every command gave `RESET-LOADER MUST BE
  USED!` until RESET-LOADER. It stops by name; why SINTRAN refuses it, and where the limit is, is not known.
- RT of a program whose description has a segment two is built for the shape lane 2 measured (section 8, DSDS:
  NPIT 2B, APIT 1B, ring 1): RT hands both segments to the host, and the host (nd100x nd100_run_load_rt with a
  second segment, sintranx rt_start) runs segment one on page table 2 and segment two on page table 1. Test
  test_rt_loader rt_two_segments (5 checks failed before). Still stop by name: a segment two with other page tables
  or another ring, a segment two with no words, a segment with READ-PROGFILE's second bank. That the program's data
  goes through page table 1 (status bit PTM set at the start) is how the nd100x run library starts it; SINTRAN's own
  code for this was not read. DSDS and DSBS now start in sintranx and end at a protect violation after their MON 33B
  (M161), so DS-BACKUP still prints "041102B: Unknown name (of server or system)".
- SET-PAGE-TABLE 0 and 3, protection bits other than RF, WP, and other alternative page tables were not measured.

## M157 - 263B GetDeviceType: MTAD lines built; device 1 from an MTAD line open (open, 2026-12-17)

On lane 2 (nd-lang probes M2DT and M2DU, docs/measurements/263b-mtad-lane2-2026-12-17.md) every terminal of the
pack but 1, 44B to 47B and 60B to 62B gives DevAttr 1005B, IOFlag 0 and 1 alike: bit 1000B, the manual's "MTAD
device", set by GDEVT (107243B in 025-S3IRPIT) when CHMTA (resident 016063B) finds an MTAD driver address
(065045B or 066225B) in word -2 of the line's datafield. Built (mon_terminal_is_mtad, the lane-2 pack's lines);
test test_mon_handlers (6 checks failed before). Open: device 1 asked from a session whose own terminal is an
MTAD line - lane 2 was asked only from the console and from 47B, neither MTAD; it stops by name.
Checked 2026-12-22 (nd-lang probe M2DV, lane2-commands/M2DV.cmds): lane 2 has no session on an MTAD line to ask
from. Its telnet server offers terminals 39, 48, 49 and 50 only (47B, 60B, 61B, 62B), all 5B in the table above,
and the console gives device 1 as 5B (IOFlag 0) and 45B (IOFlag 1) again. So this needs the carve: GDEVT
(025-S3IRPIT 107107B-107132B) takes another path when the device number is 1 before it reaches CHMTA. That path is
not decoded yet.

**2026-12-22, the carve of that path and why lane 2 cannot measure it** (MON lane high; NDInsight
tools/sintran-segment-carver/versions/L-VSX-500/re/segments-ref/025-S3IRPIT/025-S3IRPIT.asm):
- 107107B LDA I 157 reads BACKG (004004B, the word at 107266B; the name from the 52B and 347B carves). BACKG 0:
  straight to 107131B, the device number to LOGPH (010376B, the word at 107267B), as for any other number.
- BACKG not 0 and the device number 1 (107111B-107114B): 107115B reads BCHFL (B-103, 144075B). BCHFL not 0 (a MODE or
  batch job): A from the word at 144032B (107117B). BCHFL 0: X := B-146 (144032B, the pointer to the terminal's
  datafield, S3CP-PARSER/FRAMES.md); with IOFlag (,B 12) not 0 A := word 26B of that datafield, with IOFlag 0
  X := word 12B and A := word 23B of the datafield it points to (107121B-107127B). Then 107132B: A to LOGPH, and on
  through the attribute bits and CHMTA (107236B-107243B) like any other number.
- So from a session at a terminal, device 1 means the number held in the session's own datafield. That this number is
  the session's own terminal (input or output side), and so gives 1005B on an MTAD line: NOT VALIDATED - the words 23B
  and 26B were not read from a datafield. It also does not explain why the console's device 1 gives 45B with IOFlag 1
  where 44B-47B give 5B.
- Lane 2 cannot make a session on an MTAD line today. An MTAD line is a TCP/IP telnet session (SINTRAN's MTAD
  mailbox, xmsg-decode skill remote-login-paths.md). The lane-2 pack (ND5000.IMG, SINTRAN III VSX/500 L) holds no
  TCP/IP files (ndtool -l: 140 files, none named TCP, TELNET or AIP), and lane 2's machine has no Ethernet card.
  nd100x's Ethernet II card does run COSMOS TCP/IP (nd100x docs/ETHERNET.md section 6, measured on SINTRAN M with
  WD0-SINTRAN-M.IMG and a host TAP interface). Measuring this needs a new lane-2 pack with COSMOS TCP/IP installed and
  configured, an Ethernet card in the machine, and a TAP interface made on the host with sudo - new structure, not
  done. Device 1 from an MTAD line stays stopped by name.

## M156 - 220B DirectOpen and 50B OpenFile: 0 bytes in a name from an ND-100 program, built; one case open (open, 2026-12-22)

DS-BSSEG-D04 (NOTIS) starts with 220B on names of zero words (test system round 16). Measured on lane 2 as SYSTEM:
- nd-lang probe MDSB (docs/measurements/220b-dsbsseg-lane2-2026-12-17.md): 22 bytes 0 then the apostrophe, 20 bytes
  0 then the apostrophe, and a quote, bytes 0, a quote and the apostrophe each gave 021B ILLEGAL CHARACTER IN
  PARAMETER at P+1, with access 2 and 3; ndmonlib gave 057B and 056B, and the program looped on them.
- nd-lang probe M2ZN (2026-12-22): a 0 byte after other characters ("M2ZQ" 0 0 ', "M2ZQ" 0 ' with M2ZQ:SYMB there,
  "M2" 0 "ZQ" ', "ABC" 0 ') gave 021B at P+1 too, through 220B and through 50B alike (access 2, type ':SYMB'').
Built in 50B's open, which 220B shares: any 0 byte before the apostrophe in a name from an ND-100 program's memory
gives 021B (test test_mon_handlers, 8 checks failed before). DS-BSSEG-D04 itself on lane 2 (lane B, 2026-12-22, raw
logs ~/laneB-keep/lb-DS-BSSEG-D04-*): it prints nothing, loops on 220B (38053 times in 60 s, P=042647) with 34B, 33B
and 262B, and ESC gives USER BREAK AT 2176B; the same loop as sintranx now gives it. Open: run as NOTIS (the row's
user) not measured; the 220B answers in that loop are read only from [GRET] trace lines, which can show another
program's registers (nd100x trace, core lane).

- **Built 2026-12-23:** a comma in the name from an ND-100 program's memory, through OpenFile: 021B at P+1, D T as
  loaded (nd-lang probe MR50C, lane 2, as SYSTEM: "LIST-FILES:PLOTG,TERMINAL" as NOTIS-BG-SW-B02 gives it,
  "ZZQ,R:SYMB", "ZZQ:SY,MB", "ZZQ,"; application lane, NOTIS-BG-SW-B02 printed NO SUCH FILE NAME on sintranx and
  ILLEGAL CHARACTER IN PARAMETER on lane 2). Test test_mon_handlers MR50C: 3 checks failed before. Open: a comma
  through 220B DirectOpen (stops by name) and in a name read from the terminal (X 0).
- **Carve, 2026-12-25 (MON lane high).** 220B and 50B are two entries of one routine. MCTAB in 044-S3IDPIT.bin gives
  220B 103026B and 50B 103034B, both on page table 4, class 12B. In 006-S3FS these are DOPEN and OPFIL of the
  FILSYS-SYMBOLS list, next to SCROP 103031B and OLDOP 103037B. Each entry only sets the status bits SSM and SSK and
  jumps to 103041B:
  - DOPEN sets SSM and SSK;
  - SCROP sets SSM and clears SSK;
  - OPFIL clears both;
  - OLDOP clears SSM and sets SSK.
  The shared body turns the bits into a mode in ,B 147 (103046B-103063B): DOPEN -1, SCROP 2, OLDOP 1, OPFIL 0. The mode
  is tested again at 103074B (only mode 1, OLDOP, branches there) and at 103203B-103211B (not read). So the name goes
  through the same body for both calls. This fits the 0-byte names, which gave 021B through 220B and 50B alike (M2ZN).
  Whether the later mode tests send a name with a comma another way for 220B is NOT VALIDATED, so the comma through
  220B still stops by name.
  The two mode tests, read 2026-12-25 (006-S3FS 103072B-103267B):
  - 103072B-103073B: X (,B 0, the name's address) 0, a name from the terminal, goes to 103143B.
  - 103074B-103077B: only mode 1 (OLDOP) takes 103100B-103135B. Every other mode, 220B's -1 and 50B's 0 among them,
    goes to 103136B-103142B. That path fetches the name through the routine at the literal 103245B (031075B), with T
    from the literal 103244B. So 220B and 50B fetch a name from memory the same way.
  - Both paths then meet at 103151B: an apostrophe is added through 103246B. The name is then looked up through
    103255B (103171B-103177B), and its return at 103200B-103202B goes to 103203B or 103267B.
  - 103203B-103212B: for mode -1 only, the routine at the literal 103257B (053114B) is called. What follows is
    corrected below.
  The three routines, read 2026-12-25 (MON lane high; FILSYS-SYMBOLS names in 006-S3FS.asm; NDInsight
  .../L-VSX-500/re/file-system-s3fs/ROUTINE-INDEX.md). The literals hold call targets: 103245B = 031075B,
  103255B = 046231B, 103257B = 053114B. Correction: the earlier note called them unnamed; they are named.
  - 031075B is USCPS. It sets SSK and clears SSM itself on entry (031075B-031076B), so the caller's bits do not
    reach it. It copies a string from the caller's memory into the file system's frame (the index lists the
    resident copy routines COPTU, COPFU, COPYT and COPYF among its calls). 220B and 50B call it at 103141B (the
    name, to ,B 6, T 203B) and at 103147B (the second parameter, to ,B 115, T 4), and fail to 103313B on a
    normal return.
  - 046231B is FLPAR, the file-name splitter (NDInsight .../segments-ref/006-S3FS/FLPAR-MDEAB-FILENAME-RESOLVER-
    CARVE.md). It sets SSK on entry; DLPAR at 046233B is the same body with SSK cleared. Its character loop
    (046424B-046534B) fetches each byte and lets through A to Z, 0 to 9, - and the apostrophe always. It lets
    through : unless ,B 7 is A (101B), ( ) ; " and . unless ,B 7 is U (125B), and * unless ,B 7 is F (106B). Any
    other byte, a comma (054B) and a 0 byte among them, goes to 046616B and then 047031B: A 021B into the saved A,
    no skip. 103176B calls it for every mode, on the X 0 terminal path (103073B to 103143B) too, and a normal
    return goes to 103313B.
  - 053114B is TUSRT. The System Documentation manual (ND-820023-1-EN) says it checks that the current user is
    SYSTEM or RT, else error 25B, YOU ARE NOT AUTHORIZED TO DO THIS. The code fits: the refusal (053144B,
    053161B-053163B) stores 25B in the saved A and returns without a skip, and the other way out, 053135B, counts
    up ,B 4, the skip count.
  Correction to 103203B-103212B: 103210B, the STZ that sets the mode to 0, is TUSRT's normal return, the refusal.
  The skip return goes to 103211B with the mode still -1, and then to 103213B-103233B, which so are reached. So
  220B for a user other than SYSTEM or RT carries on as a 50B, with no error. For SYSTEM or RT it takes
  103213B-103233B, which are not read.
  The comma, settled from the code: the name passes FLPAR at 103176B before 220B's own step at 103207B, and FLPAR
  refuses a comma whatever the call, so by the carve a comma gives 021B at P+1 through 220B as through 50B
  (measured for 50B, MR50C). The same loop also explains the 0 bytes (021B through both, M2ZN). Not built: the
  order is carve, measure, build, and MR50D (boot 7) measures exactly this. The change and its test (the three
  MR50C names through 220B; 3 checks failed first and pass with it) waited as a patch until MR50D agreed.
  Built 2026-12-25: MR50D (MON lane low's boot 23) gave 021B at P+1 for all four names with a comma, D 17 T 1,
  and 056B for ZZQ:SYMB. Also open: a comma in a name read from the terminal (X 0). By the carve
  it gets 021B too, but that path is not built (50B stops for it by name), and the run as NOTIS is not measured.
  220B's SYSTEM and RT path, 103213B-103233B, read 2026-12-25 (MON lane high; names from FILSYS-SYMBOLS and
  SINTRAN/NPL-SOURCE/SYMBOLS/L07, LOCK=010500, UNLOC=010506):
  - 103213B-103222B: 44B (36) goes into word ,B 120, the size of a buffer there. Then SEPUS (043100B) is called with
    the name (B+6) and that buffer.
  - SEPUS takes the user part out of the name. It skips leading spaces through REMCH and passes over one leading
    quote. Without a ( next it returns A -1, no skip. Otherwise it copies up to the ) into the buffer and ends it
    with an apostrophe. At a colon it starts again, so a directory before the user is dropped. It returns:
    - a skip when the user part was copied;
    - A 21B for a quote or an apostrophe inside the ( ), or a second colon;
    - A 44B when the user part reaches 44B bytes;
    - A -1 for an empty ( ).
  - Normal return, at 103326B: A negative (no user part) goes to 103267B, the 50B path; 21B or 44B leaves at
    103313B with that code at P+1.
  - Skip return, at 103224B-103233B:
    - LOCK (resident 010500B) on the word at 120027B, then MENSY (114350B, an entry with SSM and SSK set; its body
      at 114363B is not read).
    - A normal return from MENSY goes to 103330B: UNLOC, then out at 103313B with MENSY's A.
    - On a skip: UNLOC, then DECTS (101127B, not read), then 103267B, the 50B path.
  So for SYSTEM and RT, 220B differs from 50B only for a name that names a user in ( ): the user part is checked
  and handed to MENSY and DECTS. A name without one goes the 50B way. Not read: what MENSY and DECTS do with the
  user, and what the word at 120027B holds. Not measured: any of it.
  For MR50D: its three names have no ( ), and a comma is refused by FLPAR before TUSRT, so the comma answer is the
  same for SYSTEM and for any other user. A run as SYSTEM is enough for the comma. Measuring the two 220B paths
  needs other names: a user in ( ) through 220B as SYSTEM and as a user who is not SYSTEM or RT.
  MENSY and DECTS, read 2026-12-25 (MON lane high; 006-S3FS 114350B-115010B and 101127B-101166B):
  - MENSY is one of four entries into one body at 114363B: MENSY 114350B, MRENU 114353B, ENSYS 114356B and ENUSE
    114361B. Each sets SSM and SSK its own way, and the body turns them into a mode in ,B 32; MENSY's is 3.
  - The body copies the user name (COPYS 030104B, 44B bytes) and looks it up with GMUSI (054527B). If GMUSI refuses
    with A 43B, the body goes on at 114656B; any other refusal leaves at 114734B with GMUSI's A and no skip.
  - It checks the directory (left byte of D) with CHDAV (040265B), and a refusal leaves with its A. It then fetches the
    directory entry (GDIRA) under LOCK and calls GDFKN (054341B).
  - At 114474B-114506B: when word 36B of RUSER's buffer (the password, see below) differs from the A MENSY was called
    with, and the mode is odd (MENSY's 3 is), it calls RUSEB (053721B) and leaves with A 60B. (Corrected 2026-12-25:
    this line first said "equals"; SKP IF DA UEQ ST skips the jump when they differ.)
  - Then it counts up word 25B of the directory entry (and word 26B on the way out, 114652B), and returns with a skip
    (114733B).
  - DECTS takes 1 off word 26B of one directory entry and word 25B of another, each under LOCK. It never skips. So
    for a file opened by name with a user part, 220B counts up through MENSY and down again through DECTS.
  Not read: what GMUSI's 43B and the other codes mean, CHDAV's and GDFKN's checks, and what words 25B and 26B count.
  So which name MENSY refuses, and with which code, is not known from the code. A user that does not exist is the
  first candidate, because GMUSI looks the name up. Probe MR22U (new-planc tools/image/nd100-probes, run 8a) sends
  six names through 220B, as SYSTEM and as LANE2: a user part, none, a user that does not exist, a directory before
  the user, a second colon, and an empty ( ).
  The codes, read 2026-12-25 (MON lane high). Meanings from the error table of the SINTRAN III Users Guide
  (NDInsight Reference-Manuals/ND-60.050.06, page 285), 303B from the Reference Manual (ND-60.128.5):
  - GMUSI (054527B) makes 047B "No such user name in main directory" when no user matches (054732B-054737B, count 0),
    and 045B "Ambiguous user name" when two or more match. ndmonlib already answers "(NOUSER)X" with 047B (lane 2).
    It makes 303B "You can only log in on a main directory" when bit 14 of the directory word GDIRT gives is set
    (054563B-054566B). Other codes come from the routines it calls (SEPST 21B, 44B and 47B; GDIRI 26B and 27B).
  - 43B "No main directory" comes from GNEXM (050025B), the walk over the directories, when it reaches the end with
    no match (050103B). GMUSI passes it on only when no directory was found at all (054714B-054717B). MENSY takes that
    case as a success: it goes on at 114656B and returns with a skip.
  - CHDAV (040265B) refuses with 070B "Not directory access" when bit 15 of word 27B of the directory datafield is set,
    and skips otherwise.
  - MENSY's own 60B is "Wrong password" in the table, and the code fits it. The X in the test is RUSER's buffer
    (053246B): RUSER copies the 40B-word user entry to buffer + 25B (053337B-053342B, the 25B is the literal at
    053403B), so word 36B is word 11B of the entry, bytes 18-19, the password word (NDInsight
    SINTRAN/Filesystem/on-disk-format/user-entry.md). The A it is compared with is the A MENSY was called with:
    SPUSH (003752B) loads A and D back from the caller's saved copy (LDD I at 003766B) before MENSY stores A in ,B 40.
    On the 220B path that A comes from LOCK (resident 010500B), which always returns A 0: at 010501B it exits only when
    A is 0 already, and the other path clears A at 010516B. So through 220B, MENSY gives 60B exactly when the user in
    ( ) has a password (a password word that is not 0). No password is needed or checked.
  - SEPUS's 44B is "Too long parameter", and its 21B is "Illegal character in parameter".
  - Words 25B and 26B of the directory datafield count users who are entered: CDDIR (141403B, the check before a
    directory is released) refuses with 053B "User is entered" when word 26B (141457B-141462B) or, on its other branch,
    word 25B (141467B-141472B) is not 0. MENSY counts them up and DECTS down, so 220B with a user part counts that user as
    entered while it runs.
  - What tells 25B and 26B apart (MENSY 114574B-114652B, DECTS 101136B-101164B). MENSY keeps three resident words, named
    in the L07 symbol list: CUSER 146274B := directory index in the left byte and user index in the right (114603B-
    114606B), USDI 146275B := ,B 36, USNO 146276B := ,B 37. ,B 36 starts as the user's own directory index (114421B)
    and is replaced by the T that GDFKN (054341B) returns, when GDFKN skips (114437B). Then:
    - word 25B is counted up (114575B) in the directory of the user's own entry (,B 34, from GDIRA); DECTS counts it
      down in the directory CUSER's left byte names (101153B-101162B);
    - word 26B is counted up (114652B) in the directory USDI names (114646B-114651B); DECTS counts it down in the same
      one (101142B-101150B). GDIRA (030225B) takes the whole of T, X := T x 30B + base, with no byte mask.
    So 25B counts entered users whose own user entry is in this directory, and 26B counts entered users whose USDI is
    this directory. What GDFKN's T is (which directory it chooses, and when it differs from the user's own) is not read.
    DECTS leaves CUSER, USDI and USNO as MENSY set them; whether 220B or MON puts the caller's own values back is not
    read.
  - **Measured and built 2026-12-27 (MR22U, run 8a, ~/mlow-keep b8a transcript, as SYSTEM, T 1, D 17B, type
    'SYMB'', ZQP1:SYMB there):** 01 (SYSTEM)ZQP1', 02 ZQP1', 04 (PACK-ONE:SYSTEM)ZQP1' and 06 ()ZQP1' opened (skip,
    A 101B, D T kept); 03 (QQNOUSER)ZQP1' gave 047B at P+1; 05 (A:B:SYSTEM)ZQP1' gave 021B at P+1. Built: the
    SEPUS second-colon (and, by the carve only, quote) check in 220B for SYSTEM and RT (mon_220B_DirectOpen.c);
    test test_mon_handlers MR22U, 1 check failed before (026B in place of 021B). Still open: the six names as
    LANE2 (run 8a has them, not yet read), and MENSY's 060B for a user with a password (not measured).
  So for MR22U the code predicted, before 8a: as SYSTEM, 03 (QQNOUSER) gives 047B at P+1 and 05 gives 21B at
  P+1; 01 and 04 go through MENSY (060B if SYSTEM has a password on the pack, otherwise on to the 50B open of ZQP1 and
  DECTS); 06, the empty ( ), gets A -1 from SEPUS and goes straight on to the 50B open (103326B); 02 is a plain 50B.
  As LANE2, TUSRT refuses, so all six go the 50B way (103210B, mode 0).
  - What the 50B way does with a "(user)" part, read so far: OLDOP calls SEPUS only at 103222B (mode -1), so on the 50B
    way the name keeps its "(user)" part. After FLPAR (103176B), 103267B-103311B call CPTYP (030205B, copies the 4-byte
    type) and then OPSCR (072163B) when the type double word is 0, otherwise FOPEN (067432B). FOPEN calls only FCON
    (067002B); FCON calls FFILE (065144B) and the resident FILUS (020274B); FFILE calls GCFIL (064670B). GCFIL's
    character test (064677B-064747B) runs only for a name that starts with a quote (042B). None of these is in the
    routine index as calling SEPUS or GMUSI. Where the "(user)" part is split on the 50B way, and so what LANE2 gets
    for 01, 03, 04, 05 and 06, is NOT known from the code yet: the next carve is FCON and FILUS. (The lane-2 answer
    for "(NOUSER)X" through 50B is 047B, measured earlier, so the split happens somewhere on that way.)
  - Where the 50B way splits "(user)", read 2026-12-25 (MON lane high). FILUS (resident 020274B) works on an open file
    number, not on a name. The split is in SEPOB (056645B). By the routine index's call lists it is reached as FOPEN ->
    FCON -> FFILE -> GCFIL -> GFILI -> SEPOB; which branches of FCON, FFILE and GCFIL a plain open takes was not followed
    word by word, so that this path is the one taken is NOT VALIDATED. SEPOB:
    - SEPPA (042440B) takes a leading "(...)" off the name. Inside ( ), another "(" gives 21B, and a part that is too
      long gives 44B. A "(" or ")" after the ")" gives 21B. An empty "()" is accepted.
    - SEPST (042237B) splits the part in ( ) at its first ":" into directory and user. With no colon, all of it is
      the user. A second ":" in the user part gives 21B (042370B-042372B), and so does a ";" in the directory part.
    - Directory and user both empty (056753B-056772B): the current user's own CUSER, USDI and USNO are used.
    - User only (057012B-057033B): GMUSI finds the user in every directory, then GDFKN.
    - Directory only (056774B-057011B): GMAIN, GUSEN and GUSEI look up the current user's name in that directory, and
      46B "No such user name" is given when it is not there.
    - Directory and user (057034B-057066B): GDIRI finds the directory by name (26B "Directory not entered", 27B
      "Ambiguous directory name"), then GUSEI finds the user in it, then GNFLA and GMFKN.
    No password is asked for and no user is entered on this way; access to the file is checked later (not read).
  So for MR22U as LANE2 (220B goes the 50B way), NOT VALIDATED until 8a:
    - 01 (SYSTEM)ZQP1: SYSTEM is found, and the open goes on to SYSTEM's ZQP1. The set-up gives the public RWA, so the
      open is expected to go ahead, but the access check itself was not read.
    - 03 (QQNOUSER)ZQP1: 047B from GMUSI, as measured on lane 2 for "(NOUSER)X" through 50B.
    - 04 (PACK-ONE:SYSTEM)ZQP1: as 01 if lane 2's pack directory is called PACK-ONE, otherwise 26B from GDIRI.
    - 05 (A:B:SYSTEM)ZQP1: 21B from SEPST, which refuses the second colon before any directory is looked up.
    - 06 ()ZQP1: LANE2's own ZQP1. The set-up creates ZQP1 only under SYSTEM, so 56B "No such file name" is expected,
      unless the open creates the file, which was not read.
  As SYSTEM, 02 and 06 both open SYSTEM's own ZQP1 on this way.

## M155 - 70B DELETE-USERS-FILES as SYSTEM: NAME:TYPE and a line with no manual check built; TERMINAL-STATUS partly built (open, 2026-12-14)

Measured on lane 2 as SYSTEM (nd-lang probe MPEC, docs/measurements/lane-b-round12-2026-12-14.md section 3):
- `QQNONE,Y`, no file matching: nothing printed, P+1 (as `,N`, already built).
- `QQE1:TEMP,N` with QQE1:TEMP and QQE2:TEMP there: QQE1's line `FILE 99 : (PACK-ONE:SYSTEM)QQE1:TEMP;1`, no
  question, kept, P+1. Built: the type limits the files listed.
- `QQE` with no comma: every file asked, the first one too (`FILE 99 : ...QQE1:TEMP;1? `), as for another user's
  Y. Built: such a line is kept with an empty field after the name (mon_command_ask_params_nd100), so its first
  answer is not read as the line's manual check.
Still stopped by name: an empty field after a comma, no manual check and no file matching, a type for a user other
than SYSTEM, a user, directory, version or quotes in the name.

The answers on the line, separated by spaces, as NEW-SYSTEM gives them ("DELETE-USER-FILES FMAC:PROG Y Y Y Y Y Y Y
Y"), built 2026-12-25 (nd-lang probe M317D through 317B as SYSTEM, MON lane low's boot 21, WSL
~/mlow-keep/b21-transcript.txt): each file's line `FILE n : (PACK-ONE:SYSTEM)NAME:TYPE;1` with no "? " and no line
end, one after the other; the next answer decides each file (QQF:PROG Y Y Y deleted all three, QQH:PROG Y N Y kept
QQH2); answers left after the last file taken with no message (QQJ:PROG, five answers, two files); P+1, registers as
loaded. The same boot, typed at @ as SYSTEM: no MANUAL CHECK? question (the silent lane's carve, TUSSY). Test
test_command_files M317D (3 checks failed first). Still stopped by name: another user with answers on the line, fewer
answers than files, an answer other than Y, YES, N or NO, no file matching.

TERMINAL-STATUS through 70B (INSTALL-FH-C01, probe MPEB, same page section 2): built for the own row (mode COMMAND,
the 70B line as last command, MonSession.last_command) with under a minute of CPU time and of time logged on, and
for the header alone (a known terminal nobody uses). Still stopped by name:
- another terminal running a program, or whose last line answered a question: its mode and last command;
  (2026-12-22, Ronny's answer to question 30) a program that waits for its terminal's input, or holds, or runs and is
  not inside a monitor call that waits, is built (USER, HOLD, USER). ndmonlib marks a session as inside a monitor call
  that waits when a call asked for a wait (MonSession.mon_call_waits, set by both dispatchers, cleared by the next call
  and at program load). A program inside such a wait (135B, 122B, XMSG, a full output buffer) still stops by name until
  its row is measured. Lane B (2026-12-22, probe PQWB, terminal 39): a program waiting in 122B ReserveResource
  shows USER, built (the session keeps the waiting call's number, MonSession.mon_call_waits_number). 135B from a
  background program does not wait on lane 2 (probe PQWA: USER BREAK AT 1B at once); an RT program's 135B wait is
  not measured and stops by name. Checked 2026-12-22: no file under src calls a wait itself;
  mon_wait_time and the console's wait_for_input_until are only called from the wait functions handed to the run
  library (mon_clock.c), so every wait goes through mon_request_wait;
- a batch process running a job (lane 2 showed 670 as HOLD with (SYSTEM)ND-500-MON-J): its mode and last command;
- a minute or more of CPU time, and for a terminal of time logged on. S3CP divides both with RDIV (truncates) by the
  word 9TIM2 (004122B, its value not read), OUT OF from TIMON (144115B, whose writer is in no segment carve).
  Corrected 2026-12-27 (MON lane low): a terminal's CPU-MIN and OUT OF of a minute or more are built
  (terminal_status_row in src/support/mon_command_line.c, whole minutes rounded down, 9TIM2 = 3000 read on lane 2),
  from lane 2's MTS1 case d (new-planc docs/measurements/ue-installer-commands-lane2-2026-12-21.md line 733: the own
  terminal at 2 min 2 s CPU and 3 min 21 s logged on printed 2 and 3; terminal 39, logged on about 2 minutes,
  printed 0 2). Round 73 (INSTALL-FH-C01, terminal 36 "COMMAND 0 11") prints it. What still stops is listed in
  this entry's other lines (a held batch job's log-on minutes).
An idle batch process's row is built (2026-12-21, nd-lang test-system-layout-2026-12-13.md round 35): TERMS tests the
process's INLOG word; set (a process the initial commands start, the host says so with
mon_initial_commands_set_running): OUT OF = whole minutes since its start, two blanks, an empty last command (TSB4,
round 29); not set (a typed BATCH): OUT OF 0 and the row ends (TSB5 to TSB8). Both are kept over ABORT-BATCH and a
typed BATCH (TSB2). NOT READ: which SINTRAN code sets INLOG and TIMON for the boot's batch process.
- an interval (periodic output until ESCAPE). Measured at the @ prompt 2026-12-26 (MHR15, boot 185: ",5" listed
  every 5 s, three lists in 12 s, then @ with no text after ESCAPE). Built 2026-12-26 at the @ prompt (test
  test_command_files, 3 checks failed first): the list, then MON_COMMAND_WAIT; mon_command_wait_end lists again and
  gives MON_COMMAND_WAIT again until an ESCAPE (CR LF, then @). The host must loop on MON_COMMAND_WAIT (sintranx
  shell.c: core lane, m21); one that checks once stops after the first list. The bytes, from the console byte log
  (WSL ~/mlow-keep/b185-session.log, from offset 4780): the typed line's CR LF, then each list as the header with its
  own leading CR LF and the rows, the next list straight after the last row's CR LF, and after the third list
  CR LF and the @. Still stops by name: an interval that is not digits, 0 or above 32767, in a MODE job, and
  through 70B.
TERMINAL-STATUS typed at the @ prompt: built 2026-12-26 (MHR15, MON lane low's boot 185, lane 2, SYSTEM at
terminal 1; test test_command_files, 6 checks failed first): TERMINAL NUMBER: and INTERVAL(SEC.): asked; the 70B
header and rows, then one more CR LF before the @; X, gave ILLEGAL PARAMETER and that CR LF; after the two
questions the own LAST COMMAND is the last line typed, the empty answer.

2026-12-22 (MON lane low): 9TIM2 (004122B) read on lane 2 through the monitor's data page table: 3000, so a batch
row's CPU-MIN of a minute or more is built (units / 3000, as every row; test test_batch held). A held job with log-on
minutes still stops: its OUT OF was measured only as 0.
2026-12-22 (MON lane low, run qtsb): a batch job running a program that is not in a wait showed
`670 SYSTEM USER 0 0 TIME-USED` on lane 2; built (test test_batch running_job). Still stops: a job between its lines,
its program in a wait other than 122B, a minute or more of its log-on time.

APPEND-SPOOLING-FILE LINE-PRINTER through 70B (probe MPED, same page section 4): the queue listing after it was
measured; not built, there is no spooling queue here.

## M154 - 70B MODE from an ND-100 program: both files given, and the output left out inside the program's job, built; the rest open (open, 2026-12-17)

ADA-INST-DD-A00 (test system, SYSTEM) gives `MODE (SYSTEM)X-COM-55:MODE,(SYSTEM)INSTALL-ADA:TEMP` through 70B.
Measured on lane 2 (nd-lang probes MPDA and MPDB, `docs/measurements/lane-b-round11-2026-12-14.md` section 1), as
SYSTEM: `MODE QMD1:MODE,QMO1:TEMP` printed nothing, P+1, A D T X as loaded, and the program went on; what it wrote
on its file 1 from then on went into QMO1:TEMP (the file began with it, no empty line first); after the program's
end the job's lines ran, their echo in the same file. With `TERMINAL` as the output the program's text stayed on
the terminal. This is MODE 102555B as carved (it plugs the two files into the program's record, ITEM4-MODE.md).

- **Built** (mode_from_program, mon_command_line.c; mon_mode_set_output_from_program): both files on the line and
  no job running. The program's console becomes the job's (mon_mode_console); the host carries the job out after
  the program has ended (sintranx: the shell, after the program). Tests test_command_files (MODE has a 70B door:
  1 check failed before) and the job file's bytes.
- **Built 2026-12-17** (mode_from_program_in_job): MPDB case 03, only the input file given inside the job the
  program set up. `MODE QMD2:MODE` switches the input, asks `OUTPUT FILE: ` and reads the new file's first line
  `@CC QMD2 A` as the answer (its first parameter, CC), NO SUCH FILE NAME, ` *** BATCH JOB ABORTED ***`, and the
  program ends (MON_COMMAND_END_PROGRAM); the bytes equal lane 2's session.log. Test test_command_files: 3 checks
  failed before.
- **Built 2026-12-23** (output_open, mon_command_line.c): an output file named without a user that the own user does
  not have is SYSTEM's file when SYSTEM has it, as MON 50B looks up. nd-lang probes MR70U and MR70V on lane 2, SYSTEM
  then 241B NewUser RONNY, `MODE (SYSTEM)Q70M:MODE,Q70U:SYMB` with only SYSTEM holding Q70U:SYMB (WSL
  ~/laneB-keep/qmr70u, qmr70v): with public RWA on it SYSTEM's file was written (20 bytes, then 131) and RONNY got
  none; with public R only, NOT WRITE ACCESS. This is UE-INSTALL-C01's `MODE (SYSTEM)X-COM-036:MODE,UE-TEMP:SYMB`
  after 241B to USER-ENVIRONMENT, which stopped on it in sintranx (MON lane low's run, 2026-12-23). Tests
  test_command_files (MR70V: 1 check failed before) and test_command_line. Open: the NOT WRITE ACCESS case through
  70B (lane 2 printed it and the program ended; the bytes were not read) still stops by name.
- **Open, each stops by name:** a parameter left out with no job set up; any other MODE from a program while a job
  runs (an inner level, an input file that does not open, an answer without @, an answer that opens a file); an
  input or output file that does not open with no job (not measured); the ND-500 door.
- **Not measured:** what the program reads on its file 1 after the MODE (by the carve, the job file: RIFIL).

## M153 - 245B GetNameEntry: the empty entries, the indexes past the table and the main pack's entry built (closed, 2026-12-19)

INST-BASY-I05 (SYSTEM) stopped at 245B with T 0 (test system round 15). Measured on lane 2 as SYSTEM (nd-lang probes
MB9B, MB9C, MB9D, docs/measurements/monb9-2026-12-14.md section 3), T the name index, X a 14-word buffer, A D T X as
loaded after every call: 1B to 22B skip with 14 words of 0; 24B to 37B, 40B, 77B, 100B, 177B, 400B, 1000B, 4000B,
40000B, 60000B, 70000B P+1 with 174B and the buffer not written; 0 and 100000B skip with lane 2's disc entry
DISC-75MB-1 (capacity 110121B pages, sector size 1000B, flags 2001B, transfer routine 030346B, semaphore LDN 515B);
10000B, 20000B, 77776B, 77777B, 177777B skip with words that are not a name entry. Built: the first two groups.
Still stops by name: index 0 and 100000B (what sintranx's disc answers is the owner's decision, nd-lang
test-system-layout question 22), 23B and every index not measured, the odd high indexes (what SINTRAN reads there was
not found), and the ND-500 form (not measured).

Closed 2026-12-19 for index 0 and 100000B. The owner decided that the main pack is set per SINTRAN root: sintranx
reads the drive, unit and pack name from the root's SINTRANX/settings/PACK.json (sintranx BUGS S112) and its host
gives them as directory 0 of the directory entry call (device, unit). 245B reads that through mon_hf_dir_entry(0):
on DISC-75MB-1 unit 0, the drive lane 2 measured, it skips with lane 2's entry, the same words for both indexes. A
main pack on another drive or unit, or a host that names no drive (the built-in), stops by name, because no other
drive's entry was measured. Test test_nd100_245B: the two lane-2 checks failed against the handler before the change.
Still stops by name, and these are not this entry's question any more: 23B and every index not measured, the odd high
indexes, the ND-500 form.

## M152 - 206B TerminationHandling: built for an ND-100 background and RT program and for an ND-500 program (closed, 2026-12-14)

Measured on lane 2 as SYSTEM from a background program (nd-lang probe MB8B, docs/measurements/monb8-2026-12-14.md
section 2): A the list (EnDisFlag, Flag); EnDisFlag 1 with Flag 1, 2, 0, 3 and EnDisFlag 0 with Flag 0, 1, 2 all came
back at P+1 with A 174B, D T X as loaded, nothing printed. NPL EDTRM gives 174B to a background program while TRMDEF
is 0; where TRMDEF is set is not in the NPL sources, and nothing in ndmonlib sets it. Built: a background program
gets 174B (ADA-INST-DD-A00, test system round 14).

From an RT program (MB8B started with RT by SYSTEM, nd-lang commands MB9A, docs/measurements/monb9-2026-12-14.md
section 1), as NPL EDTRM says: Flag 1, 2, 3 gave 174B; EnDisFlag 0 with Flag 0 gave A 0 (FLRTTERM cleared);
EnDisFlag 1 with Flag 0 gave 174B (RTTERM 0; where RTTERM is set is not in the NPL sources and nothing in ndmonlib
sets it). Built: MonRtProgram.term_handling holds FLRTTERM.

From an ND-500 program (nd-lang probes G206A, G206C, a direct call linked with DEFINE-ENTRY TM 37000000206B P, user
LANE2, section 2 of monb9): all seven cases took the normal return, ERRCODE 0, both parameters unchanged, and the
routine value (W1) was 1013B every time, also when W1 held k*73 straight before the call (G206C, read in its
listing). What 1013B is, read in the L07 carve of 030-S3SM5: MCALL (064451B) finds the ND-500 monitor's call-table
word for 206B (040266B) 0 and goes to ILNMO (064535B), which loads 001013B from 064615B (E1013, "Illegal monitor
call number") and goes to MONER (065373B); the manual marks 206B as not for the ND-500. Built: the normal return with
1013B in W1, the parameters not written (nd-lang docs/measurements/monb10-2026-12-14.md section 2).

## M151 - 167B AttachSegment: only SegmentNumber 0 with no segment attached is built (open, 2026-12-14)

SINTRAN III (REENT 067623B, NDInsight SINTRAN/NPL-SOURCE/NPL/RP-P2-SEGADM.NPL section 36.8): 0 skips the checks,
clears the program's bitmap and sets RSEGM 0; any other number goes through LEGSEG (ERROR 15 ILLEGAL SEGMENT NUMBER
above SGMAX or for 1, ERROR 16 SEGMENT NOT LOADED for status 0 or inhibited), the demand check (ERROR 45), the
program's own segments (back at once), RLEGSEG, WIPCHECK and the overlap checks (ERROR 42), then RSEGM := the segment.
Measured on lane 2 (nd-lang probes M33A, M33B, M33C, SYSTEM, docs/measurements/mon33-lane2-2026-12-14.md section 1):
0 came back at P+1 with A D T X as loaded; 377B printed CR LF, `  ERROR 16 AT     11; SEGMENT NOT LOADED`, CR LF,
`SEGMENT NO.:     377`, CR LF, CR LF and ended the program (and wrote a report on the error device); 130B (the
reentrant BACKUP-SYSTEM-I) was attached over the probe's own pages, which then ended with ` - STACK OVERFLOW AT
000624B`.
ndmonlib: 0 with RSEGM 0 is built (test test_nd100_167B: 2 checks failed before). Stopped by name: 0 with a
segment attached (RSEGM back to 0 and the pages, as 323B's undo; not measured for 167B), and every other number:
the shells keep no table of which SINTRAN III segments are loaded, so the ERROR 16 of M33B cannot be told from an
attach, and attaching needs the page work of 323B (core lane). GRAFS:BPUN stops here in sintranx (test system
round 14, A 167130B; the segment it passes was not read). The ND-500 entry stops by name (no ND-500 form in the
manual).

## M150 - 6B WriteScratchFile: the ND-100 form built for blocks up to 177776B; block 177777B and the ND-500 form open (open, 2026-12-14)

Measured on lane 2 as SYSTEM (nd-lang probe MB7B, docs/measurements/monb7-2026-12-14.md section 2): T the block, X
the area; blocks 0, 3 and 7777B skipped with A D T X as loaded and 5B/7B read the words back; with the block size 76B
set, the words of that size. Built as 10B WriteBlock of file 100B (OEB-BCKUP-A00, test system round 14). Still stops
by name: a block above 10000B, and 6B from an ND-500 program (no form measured). Probe MB7D (lane 2, SYSTEM, a fresh
pack): 6B at 10000B wrote and 5B read it back; 6B at 177777B skipped, after which block 0 held the words written,
5B of block 177777B skipped with zeros, and 5B of 7777B (not written) gave 022B. So 177777B is not an ordinary
block. Probe MB8E (lane 2, SYSTEM, a fresh pack, docs/measurements/monb8-2026-12-14.md section 3): blocks
10001B, 20000B and 177776B written and read back as the others, block 0 kept; built. What SINTRAN does with block
177777B is not known: it still stops by name.

## M149 - a shortened program name: several :PROG of SYSTEM, and one own :PROG against several of SYSTEM, built; the rest open (part open, 2026-12-14)

**2026-12-22, a program name with a user that is not there** (ADA-INST-DD-A00 on sintranx: its MODE file
X-COM-36:MODE names (ADA-COMMON)ADA-INST-DD-A00:PROG, and the test root has no ADA-COMMON). Lane 2 as SYSTEM, nd-lang
probe M2CU and lane2-commands/M2CU.cmds: "(QQNOUSER)ABC" at @ gave the name in quotes, CR LF, NO SUCH USER NAME IN
MAIN DIRECTORY, CR LF, an empty line; through 317B from an ND-100 program the same two lines and back at P+1, the
program going on. Built (mon_file_find_program gives 047B; mon_command_line_nd100 prints it; test
test_command_files). Measured, and what ndmonlib does: "@(QQNOUSER)ABC" at @ printed nothing (only @) - a line that
starts with @ runs nothing, as an empty line (S3CP record 255); test test_command_line, added 2026-12-25, passed at
once (checked against M2CU, no change needed). DEFINE-TERMINATION-HANDLING,B,(QQNOUSER)ABC:PROG ?/CONT printed
nothing (lane2-commands/M2TH.cmds), as ndmonlib does.
Open: the ND-500 317B path through the host's start_program (sintranx run.c gives -1 for any answer but 056B).

UE-MENU-C00 (test system, user USER-ENVIRONMENT) makes 70B "UE-RUN'"; the owner's root has UE-RUN-C03:PROG and
UE-RUN-NO-B02:PROG under SYSTEM. mon_file_find_program stopped by name on a shortened name that fits more than one
:PROG of SYSTEM. Measured on lane 2 (nd-lang run MB63, `docs/measurements/monb6-2026-12-14.md` section 3): as
USER-ENVIRONMENT, UE-MENU-C00 and UE-RUN typed at @ both printed `"UE-RUN"`, `AMBIGUOUS FILE NAME`; with
UE-RUN-C03:PROG alone, UE-RUN typed at @ started it.

- **Built:** several :PROG of SYSTEM, none of the own user: AMBIGUOUS FILE NAME. Test test_command_files UE-RUN:
  1 check failed before the change. Runs MB64 and MB65 (section 5 of that page): `(SYSTEM)UE-RUN` with the same
  two files gave AMBIGUOUS FILE NAME; with the own UE-RUN-X:PROG as well, `UE-RUN` ran the own one. Both built;
  test: 2 checks failed before the change.
- **Open:** several fits under a named user other than SYSTEM; one fit in each of the own user and SYSTEM; several
  in the own user with any in SYSTEM; and all of it for :BPUN (the owner's extension). Each still stops by name.
- **Built (2026-12-14, lane B round 11):** through 70B from an ND-100 program the host's starter was asked before the
  look-up, and sintranx's starter stopped by name on AMBIGUOUS FILE NAME (the test lane's UE-MENU-C00 stop). Lane 2
  (nd-lang probe MPDC, SYSTEM, QQR-AA:PROG and QQR-BB:PROG, 70B "QQR"): `"QQR"` CR LF `AMBIGUOUS FILE NAME` CR LF,
  nothing started, P+1, A D T X as loaded, the program went on. mon_command_line_nd100 now asks
  mon_file_find_program first and prints that. Test test_command_files: 1 check failed before.

## M147 - 120B WriteToFile from an ND-100 program on a file not opened for random write (part open, 2026-12-14)

PICDISP-07, -08 and -09 (test system, user SYSTEM) open their TAG-NAMES-nn:TAGN as file 101B with access 3,
then make 120B on it with wait flag 0, block 0, count 0. ndmonlib stopped them by name. Measured on lane 2
(nd-lang probe `MB6A`, SYSTEM, `docs/measurements/monb6-2026-12-14.md` section 1): with access 3 and with
access 1, count 0 and count 4, each came back at P+1 with A 125B (NOT OPEN FOR RANDOM WRITE), T and X as
loaded, nothing written. On lane 2 the three programs go on to open NORA-nn:NORA.

- **Built:** access 3 and access 1 give 125B at P+1 and write nothing. Test test_mon_handlers MB6A: 1 check
  failed before the change. Access 0, 4 and 5 (count 4) the same, probe `MB6B` (section 4 of that page); test
  MB6B: 1 check failed before the change.
- **Open:** access 7 and 11 still stop by name; not measured.

## M148 - 200B, the XMSG rows of the test system's round 13 that still stop by name; 347B for TCCOM (open, 2026-12-14)

Measured on lane 2 (nd-lang probes MXRA, MXRB, MXRC, SYSTEM; nd-lang
docs/measurements/xmsg-round3-lane2-2026-12-14.md). XFGET with bit 15 (IDB-XREF) is built; the rest is open:

- **XSCRS without parameter 2, or without parameter 3** (COS-XFTRA-E02 `*XFTRA`, VISI-SERVER-A05 `*VISSERVER`):
  lane 2 answers XRSOK for both forms. Without parameter 2 (no parameter 3, or parameter 3 = 1): BUILT. The
  name takes no letter; each non-secure XSLET comes back XRBUS (nd-lang probes MXRF, MXRG, MXRH, MXRI;
  docs/measurements/xmsg-round5-lane2-2026-12-14.md section 1). Test test_xmsg test_xrout_xscrs: 80 checks
  failed before the change. Parameter 2 without parameter 3 is still open: MXRG's one letter came back with
  byte 1 as sent, meaning not known; stops by name.
- **XFCLS of port 0** (PC-FT-B00): BUILT. It closes the program's port opened last that is still open
  (nd-lang probes MXRD, MXRE), T 1; with none open T 177743B, XENDP (-29, MON_XE_NDP). Test test_calling
  test_200B_xfcls_port0: 9 checks failed before the change.
- **XFGET with bit 15 when no message space is left**: not measured; stops by name.
- **XFGST** (ID-TSSERVER-B03, NOTIS): BUILT for no option, and XFWTF or XFWAK with a message waiting (nd-lang
  probes MXRJ, MXRL, MXRM; docs/measurements/xmsg-round5-lane2-2026-12-14.md section 2): the ports in the
  order opened last first, from the one after A round to A; found T 1, A the port, D the type, X the queue
  length; none T 0, X 0. Still stopping by name: XFWTF or XFWAK with none waiting, A 0 with no port open, a
  returned message first. Which form ID-TSSERVER-B03 calls is not known. XFSND 020014B (XFHIP alone) to a
  port of this system is built with it (MXRM H). Test test_calling test_200B_xfgst: 12 checks failed before.
- **An XROUT answer to a background port armed for a wake-up: BUILT; a routed letter to one: OPEN.**
  mon_xmsg_route_answer now wakes the program (restart flag, the arming cleared, one wake-up for all
  ports after XFGST+XFWAK), as nd-lang probe MXWA measured on lane 2 (docs/measurements/monb12-2026-12-14.md
  section 3): armed by XFGST 040017B, XFPST 040016B or XFRCV 040015B, the XRUNN answer to an XSLET to a
  name nobody holds brought the next 104B back at once; not armed, it waited its full time. Test
  test_calling test_200B_route_answer_wake: 9 checks failed before. Still open: an arming by XFRRH with
  XFWAK (stops by name in mon_xmsg_route_answer), and mon_xmsg_route_deliver (a routed letter to a port
  that holds a name), which still queues with no wake-up; not measured on lane 2.
- **XSCRS with parameter 2 = 0 and no parameter 3** (WP-PRINT, name client, core round 36): BUILT. It is
  answered XRSOK and makes a connection port with no seat, so an XSLET to it comes back XRBUS, the same as
  XSCRS without parameter 2 (nd-lang probes MXRP and MXRQ on lane 2, section 6). Test test_xmsg failed
  before.
- **A non-secure XSLET to a name nobody holds** (NFS-FSTAD-A00 to *TADADM, lane C round 13: it waited for
  ever): FIXED. It comes back XRUNN as the secure one does (nd-lang probe MXRO with an XFRCV that waits;
  section 5); ndmonlib had released it, from probe MONXS, whose no-wait XFRCV ran before XROUT. With the
  sender's port closed it stops by name. Tests test_xmsg and test_calling: 7 checks failed before.
- **XFPRV from a user other than SYSTEM** (COS-COSP-VSX-E02 run as a :BPUN by UTILITY): BUILT (nd-lang probe
  MXRK as UTILITY, LANE2 and RONNY; section 3): A not 0 T 177750B (XEPVR), no privilege; A 0 T 1. On real
  SINTRAN COS-COSP-VSX-E02 is an RT program loaded by its :MODE, so this answer is the :BPUN-run-by-hand case.
  Test test_calling test_200B_xfprv_other_user: 3 checks failed before.
- **TCCOM, MON 347B**: TCCOM calls NucleusFunction (A 006240B D 5 T 1 X 7) without end; ndmonlib answers
  101025B (NNOTI) as lane 2 does with no NUCLEUS. On lane 2 the pack's start-up job starts the NUCLEUS, and
  TCCOM goes on (`Lastseq / thisseq = 999 -1` and its socket loop). sintranx has no NUCLEUS server.

## M146 - 200B XFSND 003014B with A 4 D 4: TELNET-CLIEN-D01 and FTP-CLIEN-D01 stopped at their XFSMC list (FIXED 2026-12-14)

The TCP-IP clients of the TCP-M image (TELNET-CLIEN-D01, FTP-CLIEN-D01, and on the test system's
build cccd8b7 also COS-XFTRA-E02, FTP-SERVER-C07, ECHOMA, ECHOPL, ECHOUD, FINGER, TCCOM) send their
XSLET letter to "*TCP" in an XFSMC list whose last call is XFSND T 003014B (XFROU + XFSEC) with
A 4 and D 4. The handler took XFROU letters only with A 0, so the list stopped with "function
XFSND (T 003014B, A 000004B, D 000004B, X ...) is not built". SINTRAN III: XFROU ignores the magic
number in A D (COSMOS Programmer Guide ND-60.164.3, XFROU), and nd-lang probe MONZS on lane 2 (the
client's list, no TCP server running; nd-lang docs/measurements/xfsnd-xfrou-magic-lane2-2026-12-14.md)
gave T 1, A 1, D 4, X the port, then XFRCV the letter back as XMROU with byte 1 2 (XRUNN). Now XFROU
alone and XFROU + XFSEC take any A and D; XFROU + XFHIP (sent as if XFRRO, the guide, XFHIP) still
needs A 0. Test test_calling test_200B_xfsnd_rou_magic: 3 checks failed before the change.

## M145 - 70B APPEND-SPOOLING-FILE from an ND-100 program: the peripheral file look-up built, the queue open (open, 2026-12-14)

FONTLOAD (test system, phase 1) gives `APP-SPOO <the name typed>, spaces, (ND-OP)XEROX:INIT,1, ` through 70B.
Measured on lane 2 (nd-lang probe `MPBL`, SYSTEM, `docs/measurements/lane-b-round6-2026-12-14.md`): with HELP as
the peripheral file name an empty line and NO SUCH FILE NAME, P+1, also when the file to print exists;
`APP-SPOO LINE-PRINTER QQL1:DATA,1,` printed `TEXT (TERMINATED WITH '): ` and waited for the text.

- **Carved (lane B round 8, nd-lang docs/measurements/lane-b-round8-2026-12-14.md section 1):** APPES 163235B
  reads the peripheral file name first (descriptor DPFNA 044105B: type "SF", text PERIPHERAL FILE NAME: ),
  then looks it up in S3FS 165161B: GFILI 057173B with T = -1, GDIRT, ROBJE, a test of the object's type bits;
  a file that is no peripheral gives 206B NOT PERIPHERAL FILE. The file to print and the copies come after.
- **Measured (nd-lang probe MPBT, SYSTEM):** no type given and only NAME:SYMB there: NOT PERIPHERAL FILE; only
  NAME:DATA there or no file: NO SUCH FILE NAME; HELP:PROG: NO SUCH FILE NAME. The pack has no (SYSTEM)HELP:PROG
  (ndtool -t), so the earlier "HELP:PROG exists under SYSTEM" was wrong: HELP is not found because there is no
  HELP:SYMB (:SYMB is the type when none is given).
- **Built:** that look-up and its two errors, CR LF before and after, P+1 (test test_command_files MPBT, the door
  test failed before).
- **Open, stops by name:** a real peripheral or spooling file (LINE-PRINTER asks TEXT (TERMINATED WITH '): ;
  the queue entry, 165307B and the rest of APPES after the look-up are not read), a user in the name, a file
  found only under SYSTEM for another user, no parameter.
- **Measured 2026-12-14 (nd-lang probe MPBW, SYSTEM, docs/measurements/lane-b-round9-2026-12-14.md section 4):**
  `APPEND-SPOOLING-FILE LINE-PRINTER QQW1:DATA,1,` asks `TEXT (TERMINATED WITH '): ` and then
  `PRINTING MESSAGE INDEPENDANT OF SPOOLING CONDITIONS? ` on the terminal; after HELLO' and N, nothing more, P+1, A D T X
  as loaded. The queue's contents were not seen (LIST-SPOOLING-QUEUE LINE-PRINTER asked OUTPUT FILE:). Not built:
  questions on the terminal from a 70B call, and the spooling queue.

## M142 - Round 11 stops: 104B count 0 with a bad unit and 67B of other terminals built; the rest open (open, 2026-12-14)

Measured on lane 2 (SINTRAN III VSX/500 L on nd100x, private pack copy, SYSTEM on terminal 1), nd-lang probes
`tools/image/nd100-probes/MQXA.MAC` to `MQXE.MAC` and `MQYA.MAC`, nd-lang
`docs/measurements/moncall-104b-67b-monb1-2026-12-14.md`.

- **104B from an ND-100 program, built:** a count of 0 with unit type 0, 5 or 177777B comes back at once at P+1,
  A D T X as loaded, 0 basic time units gone (MQXA, MQXB, MQXD).
- **104B open:** a negative count (177777B) with unit type 0 or 5 (MQXC, MQXE): no `@` within 40 s and again
  within 90 s; after the ESCAPE the console showed only `@`, not even the program's first line, so what SINTRAN
  did is not known. Still stops by name. The PICDISP programs do not use it (next point).
- **104B in the 12 PICDISP programs, built:** their monitor-call logs (`PICDISP-01` to `-09`, `-11`, `-12`,
  `-22`) all show the same 104B, right after the program's own "Open error of TAG-NAMES-nn:TAGN": A the address
  of a list whose two entries point at one word holding 0, so count 0 with unit type 0 - case MQXA, built in
  3bbd72f (nd-lang `docs/measurements/moncall-60b-104b-users-monb2-2026-12-14.md` section 1). Their round-11
  stop came from a sintranx build older than 3bbd72f.
- **67B from an ND-100 program, built:** another terminal of the pack with nobody logged in on it (44B, 45B, 7,
  47B, and 46B from MPAZ; 77B from MONLA): the skip, A 270B, D T X as loaded. A terminal with a user logged in
  on it, and every other device, still stop by name (M115).
- **321B function 7, open, not a 321B defect:** all ten round-11 rows that stopped at "function 7 after a
  program that ended neither by 0B, 65B nor a user break" ran in the same log-in right after a program that
  ndmonlib had stopped by name (checked in the round-11 result file for every one of the ten). A stop by name is
  not a SINTRAN end, so the last error stays unknown and the next program stops too. The stop is right; the ten
  programs need their own run after a fresh log-in to show their real first stop.
- **44B GetUserEntry of UTILITY, open, data:** the test system's USERS.JSON has no `ndfs.*` keys for UTILITY (21 of its 25 users have no
  `ndfs.enter_count`); the values must come from a real pack, not be made up.
- **60B N500M from an ND-100 program, open:** measured, not built - see M143.

## M144 - 125B ForceRelease from an ND-100 program: background program of SYSTEM built, the rest open (open, 2026-12-14)

Measured on lane 2 (SINTRAN III VSX/500 L on nd100x, private pack copy, SYSTEM on terminal 1), nd-lang probes
`tools/image/nd100-probes/MFRA.MAC`, `MFRB.MAC`, `MFRC.MAC` (control `MFRZ.MAC`), nd-lang
`docs/measurements/moncall-125b-monb3-2026-12-14.md`.

- **Built:** from a background program of user SYSTEM, devices 2240B (both parts) and 2241B (output part): the
  program ends with "ERROR 00 AT <n>; ILLEGAL MONITOR CALL", "125", as for 124B. (2240B, 1) is the call of
  (TCP-IP)TCPP-D02.
- **Built (round 4):** user TCP-IP too, made with CREATE-USER by SYSTEM on lane 2 (nd-lang `lane2-commands/MFT2.cmds`,
  `MFT3.cmds`, `docs/measurements/moncall-125b-monb4-2026-12-14.md`): the same three pairs gave the same end, and
  (TCP-IP)TCPP-D02 itself ended at the call the same way, as sintranx now does.
- **Built (2026-12-27, ndmonlib 7eaa5e7):** every device and flag from a background program. MON lane high's probe MRGD
  (new-planc `tools/image/nd100-probes/MRGD.MAC`, row `MHR20D`, lane-2 boot 420) called 125B (1, 0), the input part
  of the own terminal, and got the same end ("ERROR 00 AT 5; ILLEGAL MONITOR CALL", "125"). Carved: the class routine
  BMCAL (L07 026-S3IMPIT 032247B) refuses a class-1 call from a background program before the call's routine runs
  (new-planc `docs/measurements/illegal-monitor-call-bmcal-carve-2026-12-26.md`), so the device and flag are never read.
- **Open:** users other than SYSTEM and TCP-IP, any call from an RT program (the manual's real use), the ND-500 form. The runtime report
  on the error device is not written (M105). The worker PRLS 037147B has no carve folder.

## M143 - 60B N500M from an ND-100 program: measured on lane 2, not built, waits for a decision (open, 2026-12-14)

Six programs of the test system stop at "MON 60B from an ND-100 program is not built". Measured on lane 2
(SINTRAN III VSX/500 L on nd100x with its ND-5000, private pack copy, SYSTEM on terminal 1), nd-lang probes
`tools/image/nd100-probes/MRVA.MAC` to `MRVG.MAC`, nd-lang
`docs/measurements/moncall-60b-104b-users-monb2-2026-12-14.md`.

- **What the programs pass** (A points at a list of addresses, the first the function code; manual
  ND-60.136.04A chapter 10, NDInsight carve `mon-analysis/60B-N500M/`): NFS-PLACE-FS-A00, NFS-PLACE-PC-A00,
  NFS-PLACE-PM-A00, ND-500-MON-J and SYSTEM-CONFIG start with function 15B (reserve an ND-500 process);
  OEP-PERFO-A00 with function 0B (read register 5).
- **Lane 2, 15B and 16B:** the skip return, A 0, D 0, T and X as loaded, every time - with zeros and with the
  two real programs' parameters, a second 15B while reserved, a 16B with nothing reserved, a 15B after a
  program ended holding a reservation.
- **Lane 2, the first ND-500 use after a boot starts the ND-500:** at a 0B the terminal showed CR LF,
  `> Loading Control Store`, `> Loading Swapper`; at a 15B only CR LF. So the CR LF is not 15B's own output.
- **Lane 2, 0B register 5:** back at P+1 with A and D 002324B as the first ND-500 use after the boot, and
  002007B after a 15B and 16B in the same log-in. Neither code was looked up.
- **This library:** no ND-100 handler; 60B from an ND-100 program stops by name. Not built on purpose: every
  answer above depends on whether SINTRAN has started its ND-500 since the boot, and sintranx has no such start
  (it runs each ND-500 program on a machine of its own). Copying CR LF or 002324B against 002007B without that
  state would copy output, not the mechanism.
- **Open decision:** how sintranx models the ND-500 start - question 8 on nd-lang's test-system plan page.
  Not known either: what the two 0B codes mean.

## M141 - the file layer: the last page of a file and a write at the byte pointer (partly built, 2026-12-14)

Measured on lane 2 (nd-lang probes FLA, FLB, FLC, FLD, FLE, FLG, docs/measurements/file-last-page-lane2-2026-12-14.md),
from the compiler byte comparison of round 10 (nd-lang test-system-layout-2026-12-13.md (1), (3)). Built, with
tests (5 checks failed before): 7B reads every block that starts inside the page holding the file's last
byte, the first block after it is 022B (mon_file_read_block); a 120B write at the byte pointer (block -1) from
an ND-100 program sets the byte count to the end of the write (CC-100-A's scratch file), 62B gives it.

Open:
- A 120B write at the byte pointer that starts after byte 0 and ends before the byte count: stops by name.
- The bytes after the byte count inside the last page are the disc page's old bytes on lane 2 (FLB printed
  them); the host file holds only the file's bytes, so they read as 0. MAC's listing of a source put by
  ndtool matches (zeros there too).
- 1B on a file opened with access 2 gave 124B on lane 2 (FLB 20-25): byte reads past the count inside the
  last page were not measured; 74B to 10239 on that file skipped.
- Whether the close of an ordinary file cuts the bytes after a count set by a write at the pointer (the
  host file is cut, as after 73B) was not measured.
- The ND-500 120B entry at block -1: not measured, unchanged.

## M140 - Round 31 of the test system: CLEAR-DEVICE, 70B SET-LOCAL-MODE and RELEASE-DIRECTORY, 67B by the own number, 273B and 5B built; TERMINAL-STATUS, DELETE-USERS-FILES and the rest open (open, 2026-12-14)

Measured on lane 2 (nd-lang probes MPAZ and MONRK, command files M31A as LANE2 and M31B as SYSTEM,
docs/measurements/round31-lane2-2026-12-14.md). Built, each with its test (12 checks failed before):
- CLEAR-DEVICE at the @ prompt: LOGICAL UNIT NUMBER (OCT): asked; an empty answer, 3, 3B, 5, 77 give ILLEGAL DEVICE;
  9999 NOT OCTAL NUMBER; X ILLEGAL PARAMETER; PROTECTED COMMAND for others than SYSTEM (its class). A device it
  clears was not found on lane 2: every other number stops by name.
- SET-LOCAL-MODE through 70B from an ND-100 program (INSTALL-DS-D): nothing printed, P+1, A D T X as loaded.
- RELEASE-DIRECTORY through 70B (INSTALL-GAMES-NO): a directory not entered gives DIRECTORY NOT ENTERED as at the
  prompt. An entered directory from a program stops by name.
- 67B OutBufferSpace with T the own terminal's logical device number (TPE-MON-100-B00; in sintranx a terminal is
  often not 1): 270B, as device 1. Another terminal by its number still stops by name (M115).
- 273B GetFileName from an ND-100 program (OEB-BCKUP-A00), round 32, as SYSTEM (nd-lang probes MONRK and
  MONRL, docs/measurements/round32-lane2-2026-12-14.md): T the directory and user index, A the object index,
  X the buffer; skip with `NAME:TYPE;1'` at X, the bytes after it kept, A D T X as loaded; another user's file
  SYSTEM has no access to is named too. 305B above 377B; 247B for no file, no user, a user with no files;
  026B for directory 1 (215B gives 247B there). The file is found by mon_file_name_at in the file layer, the
  same search as 215B. Still stops by name: a caller other than SYSTEM, a directory above 1, a remote file
  (bit 15 of A), the ND-500 form. Test test_nd100_273B: 9 checks failed before.
- 5B ReadScratchFile from an ND-100 program (OEB-BCKUP-A00 after 273B), round 32 (nd-lang probe MONRS): T the
  block, X the area; it is 7B ReadBlock of file 100B, the terminal scratch file, with the block size 76B set
  (block 0 after 6B, a block never written, 022B for 7777B and 177777B, 100B words after 76B 100B). Built as 7B's
  work part; the ND-500 form stops by name. 4 checks failed before.

Measured, not built (each still stops by name):
- TERMINAL-STATUS (INSTALL-FH-C01 gives TERM-STAT,,,, through 70B). From a program as SYSTEM: CR LF, then
  ` LOG.NO  USER            MODE    CPU-MIN OUT OF  LAST COMMAND` and one row per active terminal, for example
  `      1 SYSTEM           COMMAND      0     0  TERM-STAT,,,,` and the ND-500 monitor's
  `    670 SYSTEM           HOLD         0     0  (SYSTEM)ND-500-MON-J`, each CR LF; back at P+1, A D T X as loaded.
  At the prompt: TERMINAL NUMBER: and INTERVAL(SEC.): asked; 2, 5 and X ILLEGAL PARAMETER; 1B accepted. Needs the
  last command, the CPU minutes and the log-in time of every session, and the RT terminals.
- DELETE-USERS-FILES (INSTALL-UNIQ gives "DELETE-USER-FILES <name>,n" as a user other than SYSTEM). As LANE2 at the
  prompt: "DUFA,N" deleted DUFA:DATA and printed nothing (DUFAB:DATA stayed); "DUFA" asked MANUAL CHECK? and, after
  Y, `FILE 0 : (PACK-ONE:LANE2)DUFAB:DATA;1? `. As SYSTEM (prompt and 70B): no MANUAL CHECK? question; the
  first file's line is printed with no `? ` and the ",N" of the line is taken as its answer (kept), the next file
  asks `? ` on the terminal. Which files a name matches (an exact name against its abbreviations) is not settled.
  INSTALL-UNIQ stops earlier in sintranx: its own ENTER def_user line fails first.
  Built (2026-12-14, nd-lang probe MPBV, SYSTEM, 70B; docs/measurements/lane-b-round9-2026-12-14.md section 3):
  as SYSTEM with no file matching (QQVX,N) nothing printed, P+1. MPBV also gave, with QQV1:TEMP and QQV12:TEMP,
  `FILE 99 : (PACK-ONE:SYSTEM)QQV1:TEMP;1` (kept, the ,N its answer) and `FILE 100 : ...QQV12:TEMP;1? ` asked on
  the terminal (Y deleted it), as above.
  Built (2026-12-14, probes MPBY and MPBZ as RONNY, 70B, section 5 of the same page): another user with the answer
  N deletes every own file whose name the given name abbreviates, of any type, and prints nothing: QQY1,N took
  QQY1:TEMP and QQY12:TEMP, QQZ,N took QQZ1:TEMP and QQZ2:TEMP. This differs from the prompt measurement above
  (DUFA,N as LANE2 kept DUFAB:DATA); that one was not repeated, so which rule the prompt follows is open.
  Settled 2026-12-14 (lane B round 10, nd-lang probe MPCB, docs/measurements/lane-b-round10-2026-12-14.md section 3):
  as RONNY, DUFA,N with DUFA:DATA and DUFAB:DATA there deleted both, through 70B and at the @ prompt alike (one
  lane-2 run of each, ndtool -t of the packs), as MON lane round 32 also found at the prompt as LANE2. The round 31
  reading above was wrong; the rule built in 7be7442 is the one lane 2 follows.
  Built (2026-12-14, probes MPCC and MPCC2, section 2 of the same page): SYSTEM with files matching. The first
  file's line with no question (the line's N its answer), then `FILE n : ...;1? ` per further file on the terminal
  through the 70B question path (command_ask, the door called again with each answer). Y, y, YES, " Y" delete; N,
  NO and RETURN alone keep; X prints CR LF and `? ` and reads again; ESCAPE gives USER BREAK AT 2176B with the
  earlier answers done. Test test_command_files: 8 checks failed before.
  Built (2026-12-14, probe MPCD, section 2b): Y on the line. SYSTEM: the first file's line printed and the file
  deleted (no question), the rest asked. Another user: Y is the manual check, every file asked, the first too.
  Still stop by name: an answer other than Y, YE, YES, N, NO, RETURN or X, another user with an answer on the
  line other than Y or N, and another user with Y and no file matching. Open: how SINTRAN answers such a question for a program with no terminal (RT, batch) is
  neither measured nor carved (YESNO 040101B only matches the answer; where the line is read was not followed),
  and what ndmonlib's 70B question path does there was not checked.
- LIST-DIRECTORIES-ENTERED through 70B (INST-BASY-I05): ",TERMINAL" printed CR LF, CR LF,
  `DIR INDEX 0 : DISC-75MB-1 UNIT 0 : PACK-ONE`, CR LF; P+1. The form INST-BASY-I05 gives, measured 2026-12-14 with a
  file that is not there (nd-lang probe MPBR case 02, docs/measurements/lane-b-round7-2026-12-14.md section 4):
  `LIST-DIRECTORIES-ENTERED 210337,(SYSTEM)TEMP-FILE-37D:TEMP` printed NO SUCH FILE NAME, P+1, A D T X as loaded;
  with the file there (nd-lang probe MPBT case 09, lane B round 8): nothing printed, P+1, and the file then held
  CR LF CR LF with even parity. Built 2026-12-14 for a directory name that is no entered directory and is no
  short form of one, to an output file (test test_command_files, the door test failed before); an entered
  directory and the terminal as output file from a program stop by name.
  The form UE-INST-C07 gives, `LIST-DIRECTORIES-ENTERED,,UE-INST-ERMSG-C:TEMP` (an empty directory name), measured
  2026-12-14 (nd-lang probe MPBU, lane B round 8): the file not there NO SUCH FILE NAME, P+1; the file there
  nothing printed, P+1, and the file held CR LF CR LF, `DIR INDEX 0 : DISC-75MB-1 UNIT 0 : PACK-ONE`, CR LF (even
  parity, 49 bytes): every entered directory, as with ,TERMINAL. Built 2026-12-17 (MON lane 2): MonDirectoryInfo
  has the device name and unit the host gives, and the door writes `DIR INDEX n : DEVICE UNIT u : NAME` per
  directory (test test_command_files, 4 checks failed before). Still open: the built-in directory list (shell mode)
  and sintranx give no device name, so this form still stops by name there until the owner says what sintranx's
  pack is called (the same question as M153); an empty name with more than one directory and an index or unit
  above 7 are not measured and stop by name.
- LOGOUT through 70B (UE-LOGIN-C03), measured 2026-12-14 (nd-lang probe MPBS, docs/measurements/
  lane-b-round7-2026-12-14.md section 5): the time line and `--EXIT--` as at the prompt, the call never comes back
  and the terminal is logged out. Built 2026-12-14 (lane B round 8): the same log-out as at the prompt
  (mon_command_logout, that terminal only), then the program ends (MON_COMMAND_END_PROGRAM from the 70B door);
  test test_sessions MPBS, 2 checks failed before. LOGOUT with a parameter from a program stops by name.
- SET-TEMPORARY-FILE through 70B with a comma after the command word (ADA-INST-DD-A00,
  `SET-TEMPORARY-FILE,"(SYSTEM)INSTALL-ADA:TEMP"`): built 2026-12-14 for a name in quotes, as lane 2 gave it (MPBR
  case 03: nothing printed, P+1, the file made); a comma before a name not in quotes still stops by name.
- 167B AttachSegment (GRAFS:BPUN, A the address of the segment number): not measured; reentrant segments.

## M139 - 323B: a page a reentrant subsystem's first call leaves out of its areas, never written (fixed 72b5ad5; parts open, 2026-12-14)

What SINTRAN III does (lane 2, nd-lang `tools/image/lane2-commands/NBG.cmds` on a copy of ND5000.IMG with user
NOTIS and the sintranx test root's BG-UI0/1/2-EN-C04:PROG and BG-148-EN-C04:NDPF): NOTIS-BG made as
BG-100-DUMP-C:MODE makes it (segments 132B-134B, 120, 57 and 60 pages, LOGAD 100B, FLAG 121B), started, terminal
type answered 93: it draws its menu ("Cannot find the BG-PRINTERS file ...", "BG: Create  Work-area  Archive
Services"). The program's first 323B is its own segment over (0, 77B) and (110B, 60B), clear flag 1; call page 101B
(002000B) is in neither area and was never written.

Fixed in 72b5ad5: such a page goes back to the program as its own usable page through the host hook
nd100_page_unwritten (nd100x 215ab39 fills it with zeros); without the hook 323B stops by name. Checked on sintranx
(nd-lang test-system-layout page, round 25; ndmonlib 4410298, nd100x 89b6ac6): NOTIS-BG draws the same menu as lane 2
and the Create line `Chart-description  Data-table  Page`; NOTIS-IR-SW-G prints its banner
`NOTIS-IR-100 - Ver. G03 - 1987-11-01` and then stops at 122B (device 1223B, input, wait flag 0 from an ND-100
program, not measured), not on a page fault.

What the page holds, measured (nd-lang `lane2-commands/SVF.cmds`, probe MONSV as subsystem MONSVSUB, round 25):
the first run after log-in and a run after FL1 had filled Bank 1 words 2000B-177777B both read 000000B at case 2
(page 2, word 4000B), and case 3's 222 was not there at the next run's case 2. So the page is not the memory the
earlier program left (lane C's rule for a :PROG's own bank, nd100x 1c792da, does not apply to it), and zeros match.

Open:
- Only the first word of the page was read. The rest of the page is not measured.
- Measured 2026-12-22 (nd-lang probes MONFW and MONSW, `lane2-commands/SSW.cmds`,
  `docs/measurements/reentrant-unwritten-page-2026-12-22.md`): such a page reads the terminal's background segment
  on the disc, the swap copy the last program on that terminal wrote, whichever program it was. MONSWSUB read
  000000B on a fresh pack copy; after PMONFW wrote 062001B-062004B and its swap copy (323B 0, WSEGX) it read
  062002B in page 2 and 062004B in page 4, and so did PMONSW going back to 0. So the 044602B of the 2026-12-09
  MONSV run is a word an earlier program on that pack left there. ndmonlib's hook contract (nd100_page_unwritten,
  mon_types.h) now says so. nd100x still gives 0 for such a page (ndmon_page_unwritten), not the last swap copy
  written on the terminal (not changed here: nd100x is not this lane's). Which other events write the background segment (a swap-out when
  memory is short, a program's end) is not measured.
- (Earlier text) The 2026-12-09 MONSV run read 044602B there (case 2), after DUMP-PROGRAM-REENTRANT of three probes and runs of
  other probes as files. SINTRAN's page-fault path for such a page (5PAGF
  after SPLRE) is not carved.

## M138 - 200B XFDMM: the task memory limit, what is not measured (open, 2026-12-14)

XFDMM (T 45B) is built from nd-lang probes MPAH, MPAI, MONZV and MONZT on lane 2 (nd-lang
`docs/measurements/xfdmm-lane2-2026-12-14.md`): XEPRV without XFPRV, T 1 after it, and XFGET past
the limit gives XETMM (-4). Open, each stops by name:

- The limit a task has before any XFDMM (a generation value; XFGET 40000B gave XEILM, the size
  limit, both before XFDMM and under 177777B). Without XFDMM no limit is applied here.
- Whether a message counts its bytes or its size rounded up to words: MONZT's cases give the same
  answer either way. An XFGET where the two differ stops.
- What a sent, queued or XFALM-allocated message counts against its task's limit.
- XMSG L03's MFDMM 124421B has a second path, taken on bit 14 of the word at B+67B, that shifts and
  compares before it stores; it is not decoded, and nothing here takes it.
- The limit is kept in the task's own record, not in SINTRAN's task block words XTMMH/XTMML that
  XFABR reads (M132).

## M137 - 232B RenameFile: the answers not measured (open, 2026-12-14)

Built for an ND-100 program (X the old name, A the new one, through RENAME-FILE's routine
mon_command_rename_file): a rename, a type change, 056B for an old file not there, 105B for an open file
(nd-lang probe MONRN on lane 2, docs/measurements/moncall-232b-nd100-2026-12-14.md), and, for any user, 056B for another user's file not there and 070B for one there, through 232B and
RENAME-FILE alike (probes MB7C and MBC1, docs/measurements/monb7-2026-12-14.md section 3, monb12-2026-12-14.md section 1; the 070B the rename routine gives
for an own file without access is passed back too, not measured from a program). 073B (NO SPACE IN DEFAULT
DIRECTORIES) for a file not there of a user with no pages: probe MB73 case 01 as SYSTEM, ND-OPERATIONS at 0 pages
out of 0, gave N 000073 000022 000033 with X as loaded, and RENAME-FILE at the @ prompt the same answer (nd-lang
MB73.cmds and R232.cmds, lane 2 at 48 bits, 2026-12-21; built 2026-12-21, test_nd100_232B failed before). Carved:
GDEFD (055263B, 006-S3FS), asked through GFILI and SEPOB, gives SAA 73 at 055372B when no entered directory holds
the user with a non-zero double word (the pages reserved, read from lane 2 by M170, not from the code). 220B and
50B take the same answer from the open (MON_OPEN_NO_SPACE_DEFAULT_DIR). Measured from a program and built
2026-12-22 (nd-lang probe MRN32, lane B, as SYSTEM, each case on its own file, nothing renamed or made; the new
cases of test_nd100_232B failed before): a new name a file has 076B; a user part, '_' and a version in the new name
021B; a new name of 18 characters 044B; an empty old name 057B; all at P+1, D T X as loaded; an empty new name the
skip return with nothing renamed. A quote in either name measured 2026-12-22 (nd-lang probe M2RNQ, lane 2,
SYSTEM: "QR1:DATA" to QRQ1:DATA, QR2:DATA to "QRQ2:DATA", QR3:DATA to "QRB:DATA" with QRB there, "QRX:DATA" not
there to QRQ4:DATA, QR5:DATA to "QRQ5":DATA): 021B at P+1, D T X as loaded, nothing renamed. ndmonlib already gave
that (the four cases in test_nd100_232B passed when added). Still stopped by name until measured from a program:
the other answers of the rename routine, and the ND-500 form (two descriptors).

## M136 - 70B OPERATOR and HOLD from an ND-100 program: ESCAPE at the question (open, 2026-12-13)

The question and the answer are built: the door of OPERATOR (no text) and of HOLD (a parameter left out) asks, and
mon_command_line_nd100 prints the question where the cursor stands and reads the answer on the own terminal while the
program waits in the 70B (src/support/mon_call_line.c, EDIT as GCOM runs it at the terminal; NDInsight L07 carve
S3CP-PARSER GPAR.md section 3, GCOM.md). Checked against lane 2, nd-lang probe MPAP (round 24, run again in round 25
for the bytes: `000001:MESSAGE: HELLO`, CR LF, CR LF, `***.. TERMINAL      1:`, CR LF, `HELLO`, CR LF; `TIME UNIT: 2`,
CR LF; `NO. OF UNITS: 1`, CR LF, `TIME UNIT: 2`, CR LF; each at P+1 with A D T X as loaded).
Built 2026-12-13 (nd-lang probes MPAW, MPAX, MPAY, docs/measurements/round28-lane2-2026-12-13.md): HOLD 1 answered
with RETURN alone printed `TIME UNIT: `, CR LF, then `  ERROR 12 AT  52024; ILLEGAL TIME PARAMETER` as 104B prints it,
and the program ended: 052024B is the address after the MON 104B of the HOLD command body (L07 S3CP 052023B), which
got unit 0 (mon_nd100_illegal_time_parameter, shared with 104B). HOLD answered 1,2 at NO. OF UNITS: was not asked
TIME UNIT: and came back at P+1: the answer is the rest of the parameters, the body reads two (MPAV's 2,3 after
HOLD 1 waits as HOLD 1,2). Test test_nd100_70B_questions: 2 checks failed before.

ESCAPE at the question built 2026-12-14 (nd-lang probes M33E at MESSAGE: and M33F at NO. OF UNITS:,
docs/measurements/mon33-lane2-2026-12-14.md section 2): both printed the question, CR LF, `USER BREAK AT    2176B`,
CR LF and ended the program, as MPAY, MPAM and MPAO did at TIME UNIT: with the program's 70B at other addresses; the
same line is now printed and the program ended (command_ask in mon_command.c). Test test_nd100_70B_questions: 3 checks
failed before. Still open: why the address is 2176B (below), and the next program's 321B function 7 after this end
(ndmonlib notes a user break, as for ESCAPE elsewhere; not measured for this path).

Where 2176B comes from (carved 2026-12-14, NDInsight L07 re/kernel-carving/TERMINAL-ESCAPE/README.md section 5): S3CP
prints USER BREAK AT with word 0 (P) of the escape block ESCBL 144330B (S3CP 050135-050141). ESCOP 002170B fills ESCBL
with SRB 10 at 002175B on the program's own level, which writes P = 002176B. ESCER 042314B then copies the program's P
(input datafield word 25, DBABDR in ND-60.062.01) over it, except when CMDFF 144326B is not 0 or when COBST 144324B is 0
and input datafield word 22 is 1 or 12 (042335-042360). At a 70B question the copy is not made, so ESCOP's own 002176B
is printed; mon_command.c now prints that named value (MON_L07_ESCOP_SRB_P). Still open: which of the two exceptions
holds at a 70B question (a live read of CMDFF and word 22 at the ESCAPE on lane 2).
Also open: an empty answer to NO. OF UNITS:, a comma in the answer of any command but OPERATOR and HOLD,
and how long HOLD waits after an answer with a comma (the body's 104B with the two numbers, not timed).

2026-12-25, MON lane high: 317B "HOLD 0,2" (COS-BAS-IN-E04's line, at P=076672 on sintranx m13) measured with
nd-lang probe M317H (MON lane low's boot 33, SYSTEM, WSL ~/mlow-keep/b33-emulator.err): the body's 104B got 0 and 2,
both calls came back at P+1, A D T X as loaded, nothing printed, 1 basic time unit gone. L07 S3CP 052017B-052025B has
no range test, nor has the parameter reader's common part (035723B-035777B). Built for a count of 0 with unit 2 only
(test_command_files, 1 check failed first); a count of 0 with another unit still stops by name.

## M135 - 315B LAMUFunction: function 12 octal (create temporary system LAMU) from an ND-100 program (open, 2026-12-13)

Lane 2, 2026-12-25 (MON lane low's boots 21 and 23, base8, SYSTEM, background programs; nd-lang probes M2LB, M2LC,
M2LD; NDInsight 315B-LAMUFunction README, section "Lane 2, 2026-12-25"): Func 12B, Para2 0, Para3 1 and Para4 100B,
200B or 272B. Each time MON 61 gave the skip with A 577B, and 315B gave the skip with A 0 and D T X as loaded;
Para2 came back 177774B and Para4 577B (the first physical page). With Para4 100B the program then ended with
"  ERROR 31 AT     13; PERMIT VIOLATION" at the call's return address; with 200B and 272B it ran on. The call
itself refuses nothing (the silent lane's carve finds no user, ring or RT check); the fault comes from the new
memory area (write and read, no fetch) being put over the program's own code page. Not built, and not buildable
from this alone: ndmonlib has no physical pages to give Para4, and the new area's pages would have to appear in the
program's page table at the next segment set-up. Whether to model that is Ronny's question Q97.

TELNET-SERV-B05 gives function 12B with 0, 6, 272B. Lane 2, nd-lang probe MPAR (round 24): the skip return with A 0,
D T X as loaded; Para2 177774B, Para3 6 (as it was), Para4 500B written. With Para3 and Para4 0: 277B (MONLC, M116).
Read in the L07 carve (025-S3IRPIT, NDInsight segments-ref/025-S3IRPIT/025-S3IRPIT.asm; written into
mon-analysis/315B-LAMUFunction/README.md, round 25):
- the body at 065554B keeps Para4 (B+23B) aside, sets it to 0 and calls RCRS 065331B, the create routine function
  11B also uses (after its own check at 065324B); then 066065B, and sets bit 0 of word 2 of the LAMU table entry at
  X; then it gives the kept Para4 (272B) back as B+23B with B+22B 0 and calls 064537B, inside the body of function 3
  (connect, 064532B). 0 back: Para4 becomes what RCRS left in B+23B, the ok exit. An error: 065044B (inside function
  2, delete) and the error exit with that code;
- RCRS with Para2 0 sets Para2 to -2 and counts down, calling 066065B for each number until one gives 0: the
  LAMU number. 177774B is -4, so -2 and -3 did not give 0 (what 066065B tests was not read);
- RCRS with Para4 0 asks MON 61B (internal) for Para3 pages; its answer is stored in B+23B and in word 0 of the entry
  (word 1 the pages, word 2 140000B, word 3 B+34B), if ALTOF 004116B keeps A (not read). 500B is then that answer;
- the write-back at 064367B-064404B gives Para2 := B+21B and Para4 := B+23B for functions 1, 11B and 12B.
Round 26 (same README, sections "RCRS" and "The connect routine RCOL"): 066065B is GLAPP, the LAMU table entry of
a number (word 0 = 0: free); 064537B is RCOL, connect. RCOL checks the LAMU exists (300B), the logical pages lie
in 100B-277B (301B), no other connected LAMU of the program overlaps (302B), a free slot (275B), and then writes one
two-word entry {LAMU number, first logical page} into the calling RT program's access table. RCOL writes no page
table. The page table is filled by SLAMU (NPL source IP-P2-SEGADM.NPL 035103B), called each time a program's
segments are set up: for each access entry, logical pages first..first+pages-1 := {protection, first physical
page + i}; CLAMU clears them (README section "Who fills the page table"). RCRS asks MON 61B function 5 with
Para2 = pages, Para3 100B, Para4 177777B (the earlier note "word -171 := Para3" was the wrong branch); MON 61B
function 5's body (FIXC5 076540B, function table 077557B) is carved (NDInsight 315B-LAMUFunction README, section
"MON 61 function 5", 2026-12-25; read again 2026-12-26, new-planc docs/measurements/fixc5-mon61-function5-carve-2026-12-26.md):
the first run of free physical pages at or above 100B, so 500B and 577B are where SINTRAN's free memory was.
Not built: it needs (1) a physical-memory owner that hands out contiguous physical pages (sintranx/nd100x have none:
the run library maps a program's own pages, physical = virtual), and (2) an SLAMU step where the run library sets up a
program's pages. The existing hook nd100_pit_write could write the entries. Question 4 on nd-lang
docs/measurements/test-system-layout-2026-12-13.md asks who should own physical pages. It still stops by name in
mon_work_315B_LAMUFunction.

## M134 - 64B with a code above 377B: D after the call (open, 2026-12-13)

64B from an ND-100 program with A 41102B (the code ID-SERVICE-B03 gives) printed CR LF, an empty text, CR LF and
came back at P+1 with A 41102B and D T X as loaded (D 2; nd-lang probe MPAL on lane 2,
`docs/measurements/round23-lane2-2026-12-13.md`). For codes 1 to 377B SINTRAN III leaves the code in D (probes
MONPC, MONUA), and ndmonlib does that for every code, so for 41102B it gives D 41102B where SINTRAN III gave D as
loaded. Which codes above 377B keep D and why was not read in the ERMSG/QERMS carve. The text and the return are
built (metadata/sintran_error_texts_high.txt); the test leaves D out and names this entry.

Second measurement, 2026-12-26: 64B with A 2102B, called by the ND-500 monitor on a second DEFINE-STANDARD-DOMAIN
of the same name (lane 2 boot 138), printed "ND-500(0) error:      Name already used" and came back at P+1 with
A D T X as loaded (D 24B in and out). So both codes above 377B measured so far (41102B, 2102B) keep D, from two
different callers, and every code 1 to 377B measured (MONPC, MONUA) puts the code in D. That points at the code range,
not the caller, but no code above 377B has been measured with D changed or kept on purpose, and the carve has not
been read for it, so the rule is still not known and ndmonlib still puts the code in D for every code.

Second measurement, 2026-12-26: 64B with A 2102B, called by the ND-500 monitor on a second DEFINE-STANDARD-DOMAIN
of the same name (lane 2 boot 138), printed "ND-500(0) error:      Name already used" and came back at P+1 with
A D T X as loaded (D 24B in and out). So both codes above 377B measured so far (41102B, 2102B) keep D, from two
different callers, and every code 1 to 377B measured (MONPC, MONUA) puts the code in D. That points at the code range,
not the caller, but no code above 377B has been measured with D changed or kept on purpose, and the carve has not
been read for it, so the rule is still not known and ndmonlib still puts the code in D for every code.

## M133 - ESCAPE in MONED with a 300B handler: the bytes typed before it (open, 2026-12-13)

ESCAPE while MONED reads device 0 (1B) with a 300B handler on now goes to the handler with A 4, T 4214B, X the
handler, L 177777B and D 026125B (`src/handlers/mon_1B_InByte.c`, moned_escape; D is ETCI's return address into
EDIT's loop, L07 carve S3CP-PARSER TCI-ETCI.md 027127B; nd-lang probe MPAC, `docs/measurements/round22-lane2-2026-12-13.md`
section 6). Not built: on lane 2 the AB typed into MONED before the ESCAPE came in front of the next @ command
line (LOGOUT was read as ABLOGOUT). EDIT's start (026107B-026117B) copies the new line to the old line, which
does not explain it; where SINTRAN III keeps the bytes was not found. ndmonlib drops them.

## M132 - the XMSG kernel keeps two records of each port and task: its own and SINTRAN's tables (open, 2026-12-13)

The kernel's live state is in `src/support/mon_xmsg.c`: XmsgPort, XmsgTask and XmsgMessage (since 9958c50,
2026-12-03). Since M131 it also keeps SINTRAN's own tables (libxmsg `src/libxmsg/kernel/xmsg_tables.h`: the
basefield, the system elements, the port elements, the task blocks), changed at the same points (`tb_*` in
mon_xmsg.c), so XFABR looks the words up at call time. This is the step before the merge: the owner wants one
source. Not done yet, because the old records hold what SINTRAN's words do not: the message bytes (XMSG's buffer
space), the send state of a message (secure, from another system, routed-to port, return status, AAML order), the
port's opened order and the function that set its wake-up bit, the ND-500 flag, and XFPRV. Merging means those go
into a side record per element; that is a question for the owner.

Also not kept yet: XPSTA bit 2 (5PWAI, a receive with wait done on the port) is 0; when lane 2 clears it is not
measured.

## M131 - XFSIN and XFABR for XMSG-COMMAND's LIST-SYSTEMS and LIST-PORTS (partly built, 2026-12-13)

Built 2026-12-13: XFSIN after XFPRV gives T 1 and A 120200B; XFABR (T 22B, bank in T bits 14-8) gives XMSG's area
from the kernel's tables in XMSG L03's layout (addresses and sizes as lane 2; the XSHEA head of a system is its
number % 16, XMSG-COMMAND M's own lookup FXSS1 `T2%16+XSHEA.`). Test test_calling test_200B_xfabr: the layout
words of the basefield, the 16 heads and the whole system-table block equal lane 2's. Owner decision 2026-12-13,
these words are 0, never read by XMSG-COMMAND: every word of a block in none of the tables (the kernel words around
the basefield, 120625B among them, the level-5 queue table, the message table from X8MES); the basefield's crash,
level 14, scratch, work, network, link, message, datagram, frame and trace words; XTFRE; port XPSTA bits 0 (5PKOC)
and 3 (5PROU); every task block word but XTRTA and XTPRT. The check XMSG-COMMAND makes between XFSIN and the first
list is its call 2 (X8END at 120201B) and an XFGET; it gets lane 2's X8END. What it compares that word with is not
read.
Still stops by name: a remote system with a link started (its element was not seen: lane 2 with DEF-REMOTE,,D901 901
and DEFINE-FRIEND-SYSTEM 901 and no link listed the local system only, nd-lang tools/image/lane2-commands/XFS2.cmds),
a port past X7PRT (126) or a task past X7TSK (80) in use, XFABR without XFPRV, odd counts or more than 1000B bytes.

The text below is the state before the build.

XMSG-COMMAND (J00, L03 and M) calls 200B XFSIN (T 20B, A 0, D 47B, X 3) after XFPRV at LIST-SYSTEMS and
LIST-PORTS; sintranx stops there by name. Without XFPRV XFSIN answers XEPRV as measured (nd-lang probe MONZW).

Measured on lane 2 (nd-lang docs/measurements/xfabr-lane2-2026-12-13.md, every word read is on that page):
- XFSIN gives A 120200B, the address of XMSG's basefield (XINIT, `DISP 5BASE=0` of XMSG-POFTABS-L03.SYMB).
- XFABR (T 22B, bank in T bits 14-8): A the program's buffer, D the byte count, X the word address; LIST-SYSTEMS
  reads 1 word at 120201B (X8END), then 256 words at 120000B, 120400B and, in bank 7 (XBTBK), 011400B (the
  system table, X8SIR 011670B); LIST-PORTS reads 120000B again, 160000B (ports, X8PRT 160023B, 7 words each),
  152400B (task blocks, X8TSK 152563B), 160400B, 161000B, 161400B, and gives 152B for each owner's RT description.
- The basefield words fit XMSG-POFTABS-L03.SYMB word for word with the ND-100 (`@LIB 8XPTX-,`) copy of PSTAT.

Read since (nd-lang docs/measurements/xfabr-lane2-2026-12-13.md, sections from "Which program it was"):
- The program traced is XMSG-COMMAND version M (210373M, the pack's file); it holds its own table of XMSG's
  field displacements (the same as XMSG-POFTABS-L03 and XMSG-SYSTABS-L03) and prints the lists with format
  texts that name every word it reads. LIST-SYSTEMS reads basefield X7SIR, XSUSE, XSMUS, X7TO1, X7TO2, XSYID,
  XBTBK, the 16 hash heads from XSHEA, and every word of each system element (in bank XBTBK). LIST-PORTS reads
  XPLIM, XPUSE, XPMAX, X8PRT, X8MES, X8TSK; of each port XPCHN, XPSTA bits 15/4/2, XPTPT, XPQHD, XPLEN, XPCMS
  (not XPCHK); of a task block XTRTA only, which it gives to 152B (the name comes back in T A D as nd-lang probe MONWD measured).
- A second lane-2 run from a fresh boot gave every word of the ten blocks the same except 120625B, the XPCHK
  of each port (a 7-bit number per port) and one word of ERS3WD's task block.
- The physical bank of bank 0 was not measured; the program's text calls it XMSG's base field "on segment 76".

Still needed before it is built: a decision on the words XFABR copies that the two commands never read and
ndmonlib does not keep (120625B, which changed between runs; a task block's words other than XTRTA for
ndmonlib's own tasks; XPSTA bits 0 and 3); what the program checks between XFSIN and the first list; a remote
system's element (not seen on lane 2). Until then the privileged XFSIN stops by name.

## M130 - a temporary file opened with access code 8 or 9 is not emptied at its close (closed, 2026-12-13)

**2026-12-13, round 22:** SET-TEMPORARY-FILE through 70B from an ND-100 program is built (nd-lang probe MPAE,
`docs/measurements/round22-lane2-2026-12-13.md` section 2): a name in quotes of a file that is there gives
FILE ALREADY EXISTS; a name in quotes of no file makes it with 0 pages and marks it
(mon_file_set_temporary_new); not in quotes: NO SUCH FILE NAME and FILE TYPE ALREADY DEFINED as measured. Open,
stop by name: not in quotes and the file can be marked; in quotes with no type, a version or another user.

- What happens: `close_host_file` (src/support/mon_file_table.c) empties a temporary file (MON 233B,
  SET-TEMPORARY-FILE) when it was open with access code 1 or 3, and keeps it for 0, 2, 4 and 5: what lane 2 did
  (nd-lang probes MOYS, MOYV, MOYW, docs/measurements/set-temporary-file-lane2-2026-12-13.md section 4). Codes 8
  (random read/write for RT) and 9 (random read, write append) were not tried, so they keep the contents too,
  which may be wrong. A close by the end of the program goes through the same routine; that was not measured on
  its own either.
- Settled by: a probe that opens a temporary file with codes 8 and 9, and one that ends without MON 43B.
- Closed 2026-12-13: nd-lang probes MOYX and MOYY on lane 2 (docs/measurements/set-temporary-file-lane2-2026-12-13.md
  section 6). Code 8 on an indexed file owned RWAD was refused (A 102B), code 9 opened and closed: both files kept
  4880 bytes. Files opened with code 1 and left open were 0 bytes after the program ended. ndmonlib did all of
  this already; test_temporary_file.c test_close_codes_8_9_and_end. Code 8 on a contiguous file: not measured.

## M129 - 323B holds escape off only while the host call runs, not for SINTRAN III's 13.7 ms; the ESCAPE routine is carved, the 2 breaks in 11 are not explained (open, 2026-12-13)

sintranx BUGS S79. Measured on lane 2 (nd-lang probe EST, sintranx BUGS S79 round 13): SINTRAN III's 323B
takes 2746 basic units for 4000 calls, 13.7 ms per call on the emulated clock, and holds 5IESC from 071072B
to ESPLRE 071043B (RP-P2-SEGADM.NPL), so nearly all of a loop of 323B calls is spent with escape off. Here the
bit is set and cleared around a host call that takes no emulated time.

Not built, for two reasons found this round:
- The same lane-2 runs (nd-lang docs/measurements/escape-during-323b-loop-lane2-2026-12-12.md) gave 2 breaks
  out of 11 ESCAPEs. A window of 13.7 ms with escape off, a few instructions with it on, would give almost
  none. So holding the bit for 13.7 ms does not copy what lane 2 does; something else decides those 2 breaks.
- The routine that looks at 5IESC when a byte is typed is carved (L07, NDInsight
  tools/sintran-segment-carver/versions/L-VSX-500/re/kernel-carving/TERMINAL-ESCAPE/README.md): `ESCAP` 007050B in
  the resident common code, called from 026-S3IMPIT 055134B (MP-P2-TERM-DRIV.NPL 054756B) only when DFLAG bits 2
  (5SPEC) and 5 (5CTRLO) are clear. It keeps the byte as a byte when DFLAG bit 13 (5IESC) is set at that moment,
  and before that when a word picked by B+3 bit 11 (B+1, or word 1 of the block at B+0) is not 0 and not B+24.
  For the escape character (CESCP low byte) it activates the RT program MESCA, or USESC when FLAGB bit 7 is set;
  with FLAGB bit 8 set it drops the ESCAPE and sets FLAGB bit 9. Nothing in it looks at time. So the choice is the
  state of 5IESC (and of the B+1/B+24 test) when the byte is handled, which ndmonlib already copies (M128); what
  makes 2 of 11 ESCAPEs breaks on lane 2 is still open: the B+1/B+24 words and FLAGB bit 8 are not named, and where
  5IESC is clear inside a 323B loop on lane 2 was not traced. Nothing was built from the carve.
- There is also no way for ndmonlib to make a call take emulated time: MonContext.get_instruction_count is
  set by no host, and mon_cpu_executed only counts the program's own instructions.

Settled by: naming the B+1/B+24 words and FLAGB bit 8 of the ESCAPE routine, a lane-2 trace of 5IESC during a 323B loop, then a hook through which a run library lets a call use emulated time.

2026-12-22: three more programs show it. PG-UTILITY-K66 (SYSTEM), OWS-UTIL-B00 (UTILITY) and OES-NEXT-A00
(ND-OPERATIONS) loop on 34B, 33B, 27B and 323B and make no 71B. On lane 2 an ESCAPE with a 20 s wait gives no
break (nd-lang docs/measurements/ue-installer-commands-lane2-2026-12-21.md section 5.33 and recipe 14); on
sintranx PG-UTILITY-K66 broke at 271B (application lane). Read from the sintranx MON log on 2026-12-22 (fresh root
copy, SYSTEM, the name, 10 s, ESC, 20 s, one run each): OWS-UTIL-B00 broke, USER BREAK AT 54B, the log ends after
the loop's 27B; OES-NEXT-A00 did not break in 20 s (the loop ran on). The 22B and 23B of an earlier note came from
the screen only and were not seen again. Lane 2 is not one answer either: OES-NEXT-A00 broke once (USER BREAK AT
304B, nd-lang test-system-layout-2026-12-13.md) and not in recipe 14. That fits an ESCAPE that breaks only when it
lands between two 323B calls. Plan-page question 24 had
Ronny's answer on 2026-12-18 (carve 323B); the carve (nd-lang docs/measurements/323b-carve-2026-12-18.md)
shows: 323B (SPLRE) sets 5IESC at 071075B before any check and clears it in ESPLRE at 071052B only if it was
clear on entry; between the two, nearly all the time is the swap write in WSEGX (and any wait for the disc or
the swap resources). ndmonlib does the same steps around the host's swap write and decides break-or-byte when
the key is typed (M128), so the mechanism matches; what differs is only that the host swap write takes no
emulated time. The carve page decided that no delay is added, because a fixed delay would copy the timing, not
the mechanism. Building it would need a new host hook: a way for a run library to let a call (here the swap
write) use emulated time, which nd100x and sintranx do not have (see above). That is new structure, so it is a
point for Ronny on plan-page question 24, not built. These rows stay different, and this entry stays open.

2026-12-23 (MON lane high, with lane B and the silent lane): both directions are the same loop. SSY-PSHA-A05,
SSY-SECO-A05 and BA-SEG1-D04 (lane 2: no break in 300 s and two ESCAPEs; sintranx: USER BREAK AT 22B, 313B, 21B)
and IR-EDIT-SW-G03, OEC-EDIT-A00 and PLANC-100-B-I01 (lane 2: USER BREAK AT 304B, 37377B, 37246B; sintranx: no
answer, still running) all loop on sintranx on 34B (back to 13B), 33B (15B), 27B (46B), 323B (304B) (sintranx round
57 MON-log ends, WSL ~/ts57-work/res-r57-1.json and res-r57-2.json; lane 2 WSL ~/silent-lane/r57re/job09, 13, 18,
26, 27, 36). Lane B's probes SOD and SOE (323B with a list of addresses of 0 0 0 0 0 1): 0 breaks in 10 ESCAPEs on
lane 2 (WSL ~/laneB-keep/qsod-e, qsoe-e). Tested and ruled out: that 323B leaves the escape-off bit set (the VENT
path of the carve): nd-lang probe SOF (the SOD call 200 times, then a plain loop) broke at once at ESCAPE, USER
BREAK AT 47B, as M2EZL alone (4B) (WSL ~/laneH-keep/SOF-transcript.txt). So the rule stays: ESCAPE is off for the
whole 323B call on lane 2, nearly the whole loop, and the host's call takes no emulated time. Not built; waits for
plan-page question 24. NOT VALIDATED: why the three lane-2 breaks of the other direction left the loop.

2026-12-24, the silent lane on lane 2 (PG-BATCH-2 repeating 34B 33B 27B 323B, P2-2; WSL
~/silent-lane/p22l2/r.PG-BATCH-2-K66.pt2/dap.txt; not re-run by MON lane high): DFLAG of the terminal (146033B, physical
01334033B) is written with 5IESC set at P=071077B (level 1, 201 times in 60 s) and cleared by common code at P=004532B
called from 071055B (45 times); an ESC during the loop was taken as a plain byte (007064B-007067B). So on lane 2 323B
holds escape off across part of each loop, and sintranx (escape off only while the host call runs) breaks the loop
with ESCAPE in 9 of 15 runs where lane 2 does not. How long escape stays off per call, and why there are more sets
than clears, is not measured.
2026-12-24, MON lane high, the exits of SPLRE read in the L07 carve (NDInsight tools/sintran-segment-carver/versions/
L-VSX-500/re/segments-ref/025-S3IRPIT, base 032000B) against RP-P2-SEGADM.NPL 070665B-071515B; the addresses and the
instructions agree word by word in this part. SPLRE has four ways out:
- the normal end, 071515B GO FAR ESPLRE: escape on again only when it was on at entry (071043B-071055B), then
  RETSTUPR (071056B, through 071065B to RETST 010331B);
- 071111B-071115B, IF A*5SEGSIZE+SEGSTART><NSEGB GO RETSTUPR ("SOMETHING WRONG, RETURN"): the caller's background
  segment (RTREF.SEGM2+1) is not the one in NSEGB. Back to the program with nothing done and escape left off. ndmonlib
  has no NSEGB and does not make this test; when it can be true for a background program is NOT VALIDATED;
- CR15ERRD 071040B (D0; GO R15ERRD 066753B, which calls 9ERRA 012201B and goes on to RETXI 010325B), reached from
  071143B (LEGSEG's answer without 5SREEP: not a demand segment), 071150B (ring not 0), 071161B (page table not 1 or 2)
  and from CCHLIMS 071036B (an area past page 200B): ERROR 15, the program stopped (probe MONSO: (201B, 0) gave ERROR
  15 and the program ended). ndmonlib stops by name on these (mon_323B_SegmentOverlay.c);
- LEGSEG's own errors (ERRIL to R15ERRD, ERROR 16): the program stopped too; lane 2 left escape off after ERROR 16
  (M184).
So the three CR15ERRD exits all end the program; none of them can leave a loop of 323B calls running with escape off.
The one way back to a running program that skips ESPLRE is 071115B, and probe SOF (above) showed 200 normal calls leave
the bit clear.
GUESS, NOT VALIDATED, for the silent lane's 201 sets and 45 clears: the one write at level 14 (P=061243B, at the
ESCAPE) sets 5IESC itself; every later SPLRE then saves "off" and ESPLRE writes nothing. Needed: the time of that
write against the point where the sets and clears stop alternating.
Build plan (nothing built): ndmonlib already keeps the state SINTRAN keeps (mon_work_323B_SegmentOverlay: the old
state saved, escape off for the call, on again only after a normal end when it was on; left off after a stop). The
state lasts across calls and programs and is cleared by a log-out (mon_session_logout, CPRLOGOUT 072177B), as on lane
2. What is left is the time a call takes with escape off, which needs a hook for a call to use emulated time (plan-page
question 43, already open), sized from the silent lane's instruction counts. The NSEGB exit needs a lane-2 case where
it is taken before anything is built for it.
Why escape stays off, 2026-12-24. The silent lane measured it on lane 2 (PG-BATCH-2-K66, CPU instruction counts at
every DFLAG write; WSL ~/silent-lane/p22l2/r.PG-BATCH-2-K66.m and .m2). MON lane high read the source.
- The time escape is off per 323B call: 44 calls, 54,390 to 157,682 instructions, median 58,020.
- The first 45 sets saved "on" (000000) and each was cleared. Call n90 set escape off and was never cleared.
  From then on every set saved "off" (020000).
- n90's path: 071105-071136, the shadow-segment write (WSEGX, 071134), 071633, 071717-071762, 071646, 071701, 010335.
- In RP-P2-SEGADM.NPL that path is SRESER failing to reserve the swapping resources (BRESERVE gives A < 0).
  SRESER then calls SRELES (071717-071762), and 071646 sets 5WAIT and 5SWWAIT in the program's status.
  VENT (071701) moves the saved P back by one (ZPREG-1) and goes to M61RET.
  So the program waits and runs the same MON 323 again, and it never passes ESPLRE (071043).
- The second try saves DFLAG with 5IESC already set, so ESPLRE leaves escape off from then on.
  SINTRAN III does this itself; it is not an ERROR 15 exit and not the 071115 exit.
- NOT VALIDATED: the source has WSEGX at 071607 going to FELLS, but the trace went through 071633 (SRESER).
  So the L07 code there differs from this source; the bytes at 071607 are not read.
For ndmonlib: no 323B call waits for swapping resources there, so this path never runs. Only 323B's time
remains, as before.
The bits at 071646 (L07 symbol lists): BSET ONE 170 sets bit 17B, 5WAIT (17B); BSET ONE 100 sets bit 10B, 5SWWAIT. The
symbol list gives 071607 WSEGX, 071633 SRESER and 071717 SRELES, as in the source.
Checked against the write log, 2026-12-24 (MON lane high; WSL ~/silent-lane/p22l2/r.PG-BATCH-2-K66.pt2/dap.txt, a
write watch on the terminal's DFLAG word, physical 1334033B). There were 247 writes in about 14 s. 201 set bit 13 (5IESC,
escape off) at P=071077B on level 1, and 45 cleared it at P=004532B on level 1, called from 071055B. One more set came
from level 14 (P=061243B). The sets and clears take turns at first; after the last clear, every set has no clear. So the
log agrees with the instruction-count run: escape is off during each call until one call goes the waiting way, then
off for good. The instruction counts (44 calls, median 58,020) are the silent lane's (.m and .m2 runs), not this log.
The contract for sintranx, as measured:
1. Each 323B call saves DFLAG, sets escape off, and on a normal end puts back what it saved. ndmonlib does this now.
2. Escape stays off for as long as the call runs on the machine (median 58,020 instructions). An ESCAPE that comes in
   then is taken as a plain byte. sintranx runs the call at once, so the window is nearly nothing. This needs the
   call to use emulated time: plan question 43, still open. It does not fit in the handler alone.
3. When SRESER cannot reserve the swapping resources, the program waits (5WAIT, 5SWWAIT) and runs MON 323 again. The
   second try saves "off", so escape stays off until log-out. ndmonlib could keep that "off" state (it already keeps
   DFLAG across calls). But what makes the reservation fail is another holder of the swapping resources, and sintranx
   has no such holder and no way to tell ndmonlib "busy". So this needs a new host interface: a question for the core
   lane, not built. NOT VALIDATED: what held the resources on lane 2 at call n90; the log does not show it.
2026-12-26, MON lane high, sintranx rounds 62 and 65 (the same programs, the same steps): of the rows that loop on
27B and 323B and get an ESCAPE, 8 of 49 answered USER BREAK in round 65, and 16 rows gave a different answer
(break or no break) in round 65 than in round 62. On lane 2 DS-SEG1 ignored the ESCAPE (boot 60). So on sintranx the
answer for the same program changes from run to run, which fits an ESCAPE that breaks only when it lands between two
calls; nothing new is built, this still waits for plan question 43.

## M128 - an ESCAPE typed while escape is off was taken as a break by a later read (fixed 2026-12-12)

SINTRAN III decides break or byte when the ESCAPE is TYPED, from 5IESC at that moment: an ESCAPE typed while 323B
has escape off is stored as 33B and the next 1B gives 33B even after escape is on again (nd-lang
`docs/measurements/escape-during-323b-loop-lane2-2026-12-12.md`, PESS traced: `SE000033`; sintranx S79). ndmonlib
left typed bytes in the console until a read or poll moved them, so the choice was made at the read. Fixed in
`mon_escape_enabled_of`: before 5IESC is cleared on the served session's own terminal, the bytes typed while it
was set are moved into the buffer (mon_tin_arrive) by the rule of that time. Test test_sessions
escape_typed_while_off (1 check failed before).
The other way, fixed 2026-12-12: an ESCAPE typed while escape was ON but still in the console when 5IESC is
SET (nothing polled between) was later taken as a byte; on lane 2 an ESCAPE typed with escape on broke the loop (the same
measurement). `mon_escape_enabled_of` now moves the bytes before it in and, when an escape character is next in the
console, marks it as typed with escape on (session tin_escape_typed_on); `mon_is_escape_break` takes it as a
break whatever 5IESC is, until it is taken. Test test_sessions escape_typed_while_off (2 checks failed before).
The console gives no typing time, so the moment of the change of 5IESC stands for it: a byte still in the
console then was typed before it.

## M126 - 111B SetClock is built for the ND-500 form only; parts of UPDAT are not carved (2026-12-12)

Built from the bytes of the worker UPDAT (025-S3IRPIT 041147B, MCTAB[111B] 044-S3IDPIT 005731B): the limit
tables 041135B-041146B (minute 0-59, hour 0-24, day 1-31, month 1-12, year 1982-2000; the years agree with the
@UPDAT command on lane 2, nd-lang `docs/measurements/sintran-date-window-2026-12-01.md`), hour 24 only with minute
0, seconds and units cleared. `mon_clock_set` (mon_clock.h) is the public call, also for hosts. Tests test_dates
and mon_handlers (3 checks failed before).
Days 29-31 built (2026-12-12): UPDAT gives month and year to MNTH1 and takes the day when T < -day (L07
041175B-041202B). L07's MNTH1 (027310B) reads 0 in the L07 and M06 carves; the K05 carve has it at 014063B,
word for word XC-P2-2.NPL's code (T = -(days + 1), February -35B, one less when year AND 3 is 0), and that T
fits L07's test. Built as K05's register steps (mon_clock.c mnth1). Tests test_dates (10 checks failed before)
and mon_handlers.

Hour 24 with minute 0 built (2026-12-13): 24.mm of the day set for an hour, then 01.00 of the next day, as
KALDR carries (XC-P2-2.NPL 027260B-027320B). Lane 2 @UPDAT 0,24,12,12,1988: 24.00.01 12 DECEMBER, 24.01.05,
01.06.11 13 DECEMBER (nd-lang round19-lane2-2026-12-13.md, U24A). test_dates, 6 checks failed before. The
limits table STRT (L07 004644B) is not readable in the carved resident image; the 24 taken off is measured.

Open, each stops by name:
- an illegal value: SINTRAN III stops the program with a message through 9ERRA (012201B); the text is not carved.
Not done: the ND-100 form (no calling block), the manual's user rule (user RT and SYSTEM; the worker checks no
user), the panel clock, RT programs started by the new time.

## M125 - the logical-device database is partly built (sintranx PLAN C9, 2026-12-12)

Terminal type (CTTYP) and the 52B mode now live in one record per terminal of the list
(`include/ndmon/mon_device_records.h`, `MonSystem.devices`), with start values from the host's
`DEVICES.JSON` (`terminal_type` for every terminal, `devices` per number; none given: 0). Measured on lane 2:
a type set while logged in stays over LOGOUT and a new log-in (nd-lang commands TTL,
`docs/measurements/terminal-type-over-login-2026-12-12.md`); the mode stays too, and a log-in clears only
bit 4B - 17B became 13B, 10B stayed 10B (commands TML, probe GTMOB,
`docs/measurements/terminal-mode-over-login-2026-12-12.md`). `mon_login.c` cleared bits 0-3 before (the
manual's rule); test test_sessions (device_records), 2 checks failed before.

Open:
- Done 2026-12-12: DFLAG and BRECH are in the record (`dflag`, `brech`). 71B/72B, 323B (through
  mon_set_escape_enabled), DISABLE/ENABLE-ESCAPE-FUNCTION of another terminal (mon_escape_enabled_of) and the
  driver step (mon_terminal_take_char, mon_terminal_flags_get) read and write the record; a number with no
  record keeps the session copy. The log-out clears 5IESC: CPRLOGOUT, NDInsight
  SINTRAN/NPL-SOURCE/NPL/RP-P2-1.NPL 072177B. Test test_sessions device_records, 3 checks failed before.
  317B writes no DFLAG word in ndmonlib (read in mon_317B_ExecuteCommand.c), so it had nothing to switch.
- TINFO, CESCP and the other driver words are still in each session's TerminalState; 336B writes the
  session copy.
- DFLAG start value: the record starts at 0; lane 2 read 1 in memory for terminal 39 with nobody on it,
  0 for terminal 1 with SYSTEM, 1 in the image for both, and 4000B on terminal 1 after
  TERMINAL-MODE,Y,Y,Y,Y (bit 11, capitals) (nd-lang change-datafield-terminal-lane2-2026-12-12.md
  section 2). Who clears bit 0 and whether 52B writes bit 11 of DFLAG is not carved; not modelled.
  Carve read 2026-12-12: bit 0 is 5ECHO (5ECHO=000000 in the J and K03 SYMBOL-1-LIST / FILSYS-SYMBOLS and the
  N500 symbol tables). TTGET sets it when a read finds nothing waiting (13-MRES-SINI 110616B; MP-P2-N500 141402B);
  the driver clears it at a break and when the output buffer is locked (MP-P2-TERM-DRIV 055214B, 062013B,
  065166B). Nothing found sets it for a terminal nobody uses: the 1 on a free terminal is the start value in the
  image (lane 2 read 1 in the image). Done 2026-12-12: 5ECHO is one copy, bit 0 of the record DFLAG
  (`MON_DFLAG_5ECHO`, `mon_driver_echo` / `mon_driver_echo_set`); the session field `tin_driver_echo` is kept
  only for a session whose terminal has no record. Every reader and writer goes through it (TTGET on an empty
  read, the break, a new console). A free terminal starts at 1; a session that starts on a terminal clears it
  (the same inference as before: its line ended at a break). Test test_sessions device_records, 3 checks
  failed before. Open: bit 11 (capitals after TERMINAL-MODE) and the locked-output-buffer clear (062013B,
  065166B: ndmonlib has no locked output buffer) are not modelled.
- GTPB: a type 17B by SYSTEM gave terminal 48 while nobody was on it read 0 from 16B for LANE2 after he logged
  in there (nd-lang `docs/measurements/terminal-type-gtpb-zero-2026-12-12.md`). A later run did not show it: SET-TERMINAL-TYPE 39,93 on a free terminal stayed over the connect,
  ESCAPE and the log-in, for SYSTEM and an ordinary user, read by the command and by ND-100 16B (nd-lang commands
  TTF1, TTF2, probe GTPD, `docs/measurements/terminal-type-over-login-2026-12-12.md`). ndmonlib follows that and
  keeps the type (until 2026-12-12 it cleared a type set on a free terminal when a session came; test
  mon_handlers, 1 check failed before the change). What gave GTPB its 0 is not known: it was an ND-500 PLANC
  program, the 17B call, terminal 48 and user LANE2, and none of these has been tried alone.
- The start mode 10B is what terminals 1 and 39 gave after the boot; bit 10B stayed after
  TERMINAL-MODE,N,N,N,N. Not known which parameter, if any, clears it.
- Carved since (NDInsight L-VSX-500 `re/mon-analysis/52B-TerminalMode` and `306B-GetTerminalMode`, bytes
  re-read 2026-12-12): MTERM jumps over its FLAGB bit 5 write (046645B), so 52B never writes bit 10B; it gives
  A 2 for devices 100B-177B and A 201B for a mode outside 0-17B. The ND-100 form now does the same (test
  mon_handlers, 6 checks failed before). GTMOD reads 10B from FLAGB bit 5; ndmonlib's 306B answers agree with
  it. Open: the ND-500 52B was not traced to MTERM and still writes bit 10B; what writes FLAGB bit 5 is not
  carved; the log-in code that clears bit 4B is not found in the carve. 16B/17B (MGTTY 044630B, MSTTY 044626B) are carved, but the carve does not
  show which datafield word their shared body reads.
- CHANGE-DATAFIELD (SINTRAN-SERVICE-PROGRAM) is measured (nd-lang change-datafield-terminal-lane2-2026-12-12.md:
  the dialogue, the field names, a write to memory only) but not built: ndmonlib has no SINTRAN-SERVICE-PROGRAM,
  and the record holds only CTTYP, the mode, DFLAG and BRECH of the fields the command shows.

## M127 - 336B: set 8-bit unmodified on a terminal other than the console stopped by name; LINKER-B01 in a sintranx window (fixed 2026-12-12)

LINKER-B01:DOM started in a sintranx desktop terminal window (logical device 44B) stopped at its 10th call:
336B function 12B with the array [44B, 0]. Measured on lane 2 (nd-lang probe MONIG, commands MNG2,
`docs/measurements/terminal-8bit-other-terminal-2026-12-12.md`): [47B, 0], [47B, 1], [1, 0], [0, 0], [44B, 0] and
[1, 1] all gave P+1 with 356B, the array and D T X kept, from a program on terminal 1 and from one on terminal 39.
The ND-500 form now answers as the ND-100 form: 356B from the program's own line when it has 7-bit characters,
whatever the two words say. Test mon_handlers (4 checks failed before). Open: a line with 8-bit characters (TINFO
58BIT) still stops by name; the device words were measured from an ND-100 program only (the same IOMTY worker).
LINKER-B01 run in a sintranx window after the pins move: sintranx PLAN.
Not verified when written: the nd500x ae0183e and nd100x 6594016 commit messages say "LINKER-B01 runs in a
sintranx window"; nobody had run it then. The sintranx core agent is checking it.

## M123 - 260B UserControl and 313B InBufferState stopped on every terminal other than 1 (fixed 2026-12-12)

Both handlers stopped by name for a session not on terminal 1, the same guard as 306B (M122). In sintranx every
terminal window is another terminal, and COS-CONN-TO-E02 stopped at 260B after the 306B fix. Measured on lane 2
(nd-lang probes USCNA and IBSTA, commands USC2, `docs/measurements/user-control-other-terminal-2026-12-12.md`):
terminal 39 gives the same answers as terminal 1. Fixed: only an RT program still stops by name. Test
test_sessions (user_control, in_buffer_state), 4 checks failed before.

Every handler was searched for a terminal-1-only stop (`terminal_no != 1` and the like). Left: the OPERATOR
command through 70B (`mon_command_line.c`, "OPERATOR on another terminal than 1 (not measured)"). The other
matches are measured answers, not stops (2 as the error device on another terminal in 22B, 24B, 162B, 504B,
36B, 307B, 263B; 254B; the log-in and TAD rules).

## M122 - 306B GetTerminalMode stopped on every terminal other than 1 (fixed 2026-12-12; free terminal open)

`src/handlers/mon_306B_GetTerminalMode.c` stopped by name for any session not on terminal 1, so
COS-CONN-TO-E02 stopped in sintranx, where every terminal window is a terminal other than 1 (sintranx
BUGS S80). Measured on lane 2 (nd-lang probe GTMOB, commands GTM2,
`docs/measurements/get-terminal-mode-other-terminal-2026-12-12.md`), terminal 1 set to 17B first,
terminal 39 (47B) at 10B: T 1 gives the mode of the caller's own terminal (10B on 39, 17B on 1); T 47B
gives terminal 39's mode from either terminal; T 50B and 0 give 33B at P+1.

Fixed: T 1 and T = the own terminal number give the own mode; another terminal with a session gives
that session's mode (`mon_terminal_mode_other`); 50B gives 33B. Test test_sessions (get_terminal_mode),
5 checks failed before. Open, stopped by name: a terminal nobody uses - on lane 2 terminal 39 gave 10B
before anyone logged in there, and ndmonlib keeps no start mode for a free terminal; the log-in
difference is fixed under M125 (a log-in clears only bit 4B, measured with commands TML). An RT program and the ND-500 form are still not measured.

## M121 - 323B SegmentOverlay did not disable ESCAPE while it runs (fixed 2026-12-12; timing open)

SINTRAN III's SPLRE (NDInsight `SINTRAN/NPL-SOURCE/NPL/RP-P2-SEGADM.NPL`) sets 5IESC in the caller's
terminal DFLAG at 071072B and keeps the old DFLAG; at the normal end (071515B, ESPLRE 071043B) it clears
the bit only when it was clear before. The error exits (CR15ERRD 071040B, RETSTUPR at 071111B) do not pass
ESPLRE and leave the bit set. ndmonlib's 323B did not touch the bit (sintranx BUGS S79).

Fixed: `mon_work_323B_SegmentOverlay` does the same around its work. Test test_command_line
(segment_overlay_escape), 2 checks failed before. Open: a host 323B takes no time, so the bit is set only while no ESCAPE can arrive; copying the bit alone
is not expected to change what sintranx does for a loop of 323B calls (not run in sintranx). On lane 2 such
a loop is not broken (probe ESB). When SINTRAN's terminal driver looks at a typed ESCAPE
relative to the program's monitor calls is not read: the routine that handles ESCAPE is not in the NPL
sources and its carve is not done. Needed: that carve, then the rule built from it.

## M120 - 70B from an ND-100 program: the name read with SINCO/COMAB (fixed 2026-12-11; TOO LONG PARAMETER open)

`mon_command_line_nd100` (70B) still cuts the name at a space or comma and looks it up with the
two-pass `mon_command_find`; the @ prompt already reads it with `s3cp_sinco_word` and `s3cp_comab`
(the L07 carve: SINCO 051611B, ABL1 035457B, COMAB 035344B). Measured on lane 2 with nd-lang probes
MONNC and MONND (2026-12-11, nd-lang `docs/measurements/moncall-70b-lookup-lane2-2026-12-11.md`), the
same PMONND:PROG then run in nd100x --shell:

| Text given to 70B | SINTRAN III | ndmonlib |
|---|---|---|
| `CC(X)`, `CC(X) HELLO` | nothing printed (CC: the name ends at `(`) | `"CC(X)"` NO SUCH FILE NAME |
| `CC(X)WHO-IS-ON` | nothing printed | not run (the program stopped before it) |
| `TERMINAL-MODE-MODE,,N,N,,` | `"TERMINAL-MODE-MODE"` TOO LONG PARAMETER | stopped by name |
| ` WHO-IS-ON`, `  WHO-IS-ON` (leading spaces) | nothing printed | nothing printed (equal) |
| `WHO-IS-ON-ON`, `WHO-WHO-IS-ON` | the name in quotes, NO SUCH FILE NAME | equal |
| ` CC X`, `TERM-MO,,N,N,,`, `T-M,,N,N,,`, ` TERMINAL-MODE,,N,N,,` | nothing printed | equal |

Every case came back at P+1 with A D T X as loaded, on both. `W-I-O`, `WHO-IS` and `W-IS-ON` ran
WHO-IS-ON on lane 2; ndmonlib stops by name there (WHO-IS-ON is not built through 70B). The fix is to read
the name with `s3cp_sinco_word` and look it up with `s3cp_comab`, as the @ prompt does; not done yet.
Not known: why TERMINAL-MODE-MODE gives TOO LONG PARAMETER (a program name longer than 16 characters is
the first guess, NOT VALIDATED).

Fixed 2026-12-11: `mon_command_line_nd100` reads the name with `s3cp_sinco_word` and looks it up with
`s3cp_comab` in 3COMT, as `mon_command_begin` does at the @ prompt. `CC(X)`, `CC(X) HELLO` and
`CC(X)WHO-IS-ON` now run CC (nothing printed), and a text that begins with a space is the empty name
(nothing runs). Test test_mon_handlers "the name as SINCO reads it": 3 of its 7 checks failed before.
When COMAB finds no command, the program name is still cut at a space or comma as before (MONPU): how
SINTRAN reads a program name after a failed lookup from 70B (a `:` or `(` in it) was not measured.
Still open: TERMINAL-MODE-MODE,,N,N,, stops by name (the comma rule) where SINTRAN printed TOO LONG
PARAMETER, cause not measured; W-I-O, WHO-IS and W-IS-ON now find WHO-IS-ON and stop by name because
WHO-IS-ON is not built through 70B.

## M119 - A remote LIST-FILES or COPY-FILE held the SINTRAN thread until the other system answered (fixed, 2026-12-11)

- **What was wrong:** `src/cosmos/mon_fa_client.c` ran the COSMOS conversation in a loop
  (`while (!done) pump()`, up to 10 minutes) inside the command. In sintranx the command runs on
  the one kernel thread, so while a slow or silent server was asked, every other terminal's and
  program's monitor calls waited (nd-lang `docs/analysis-cosmos-xmsg-placement.md`).
- **Fix:** the command starts a job and returns `MON_COMMAND_REMOTE` at once. The host steps the
  jobs after each call (`mon_fa_client_step`) and the terminal that typed the command waits on its
  own thread, asking with `mon_command_remote_poll`. The host gives the link (`reach`, never
  waits), the time (`now`), a wake (`wake`) and whether the link still runs (`alive`) through
  `MonFaClientHost`; a link that stops ends the job at once instead of at the 10-minute limit. A host with no
  `MonFaClientHost` (nd100x and nd500x in shell mode) stops a remote name with a plain text.
- **Test:** `test/unit/test_fa_client.c` `quiet_server`: against a server that never answers, the
  command returns at once, a local LIST-FILES runs while the job waits, the job ends by the
  client's own timeout, and a job given up is freed. The two capture replays still match.
- **Not measured, stays as before:** what SINTRAN prints for ESCAPE during a remote command
  (ESCAPE is not read during the wait), and for a server that goes silent (M91).

## M117 - ND-100 form of 151B GetRTAddress (2026-12-11): built as measured; an empty or odd name open (open, 2026-12-11)

Measured on lane 2 with nd-lang probe MONMC (SYSTEM on terminal 1, private pack copy), nd-lang `docs/measurements/moncall-151b-122b-343b-nd100-2026-12-11.md`; built
in `mon_work_151B_GetRTAddress`. A the address of a one-word list holding the address of the name (up to the
apostrophe or seven characters); always back at P+1 with A the RT description address, 177777B for a name no
RT program has (lane 2: DUMMY 012071B, DMASRV 014773B, BAK01 023337B, MONMC 015123B; PACT0, NOSUCH, small
letters, DUMMYXY 177777B). Here the names are those of this system's RT programs: the terminals' background
programs and the RT LOADER's table (ndmonlib's own addresses). SINTRAN's own RT programs of the lane-2 system
(DUMMY, DMASRV, ...) are not programs here, so XMSG-FIDO-L03 (DUMMY) and BACKUP-SERV-H01 (DMASRV) get 177777B
where lane 2 gave an address; X25-PTEST-C00 (PACT0) gets 177777B as on lane 2.

Open, each stops by name: an empty name; a byte outside 041B-176B. The ND-500 form (the registry entry stops
by name).

## M116 - ND-100 form of 315B LAMUFunction (2026-12-11): the measured answers with no LAMU defined built; creating a LAMU and the rest open (open, 2026-12-11)

Measured on lane 2 with nd-lang probes MONLB and MONLC (SYSTEM on terminal 1, private pack copies), nd-lang
`docs/measurements/moncall-315b-nd100-2026-12-11.md`; built in `mon_work_315B_LAMUFunction`. A the address of
a list of the addresses of Func, Para2, Para3, Para4; errors at P+1 with the code in A, success the skip
return with A 0; D T X and the cells as loaded. Function 0 or 13B and above 174B; LAMU 0, 77B, 377B, 400B
271B; functions 2, 3, 7, 10B on LAMU 1 (10B also 2) 300B; function 4 on 1 and 2 276B, on 177777B success;
function 4 with para3 and para4 1 274B; functions 11B and 12B with para2 0 277B. No LAMU can exist here,
since function 1 stops by name, as none existed on the measured pack.

Open, each stops by name: function 1 (create), and so any LAMU that exists or is connected; LAMU numbers 3
to 76B and above 400B; any other para3/para4; a LAMU number not measured for its function. The ND-500 form.
The value TELNET-SERV-B05 and XBU0001R pass as para2 to function 4 was not found.

Measured 2026-12-23 (nd-lang probe M2LA, SYSTEM on terminal 1), after round 52 stopped OR-MAIN-EN-C00 at function 4
with 133B 0 36153B: function 4 on LAMU 133B with para3 0 and para4 36153B or 0 271B, with para3 1 and para4 36153B
274B; function 4 on LAMU 3 276B. Built (ndmonlib, test_mon_handlers, 4 checks failed first). LAMU 4 to 76B and 134B
to 377B still stop by name.

Measured 2026-12-13 (nd-lang probe MOZV, docs/measurements/round19-lane2-2026-12-13.md section 8): function 12B
with Para2 0, Para3 6, Para4 272B, as TELNET-SERV-B05 calls it, succeeds (skip, A 0) and writes 177774B into Para2
and 500B into Para4; with Para4 0 it gave 301B, with Para3 1 302B. Not built: ndmonlib has no LAMUs, and what a
program does with the LAMU it got (connect, its pages) has to work too. Still stops by name.

Measured 2026-12-14 (nd-lang probes MONLE, MONLF, MONLG, SYSTEM on terminal 1, two boots for MONLE; nd-lang
docs/measurements/moncall-125b-monb4-2026-12-14.md section 5): function 12B with Para2 0, Para3 1, Para4 100B, as
XBU0001R calls it, ended the program with "ERROR 31 AT 44; PERMIT VIOLATION" (44B is the probe's word after the
MON) and the runtime report "Permit violation" on the error device. Also measured: 12B 0 6 272B the same as MOZV;
12B 0 1 0 301B; 12B 0 0 100B 277B; 12B 1 0 0 277B; 11B 0 1 100B 277B (each at P+1, cells unchanged). Why the
program ends with a permit violation is not known: the carve (NDInsight mon-analysis/315B-LAMUFunction) reads the
create and connect routines but not MON 61 function 5 or the page-table set-up after the call. Not built; XBU0001R
still stops by name.

Measured 2026-12-26 with XBU0001R itself (MON lane low's lane-2 boot 142, SYSTEM, WSL ~/mlow-keep/b142-emulator.err
lines 31116-31122, the same call sintranx m18 stops at, NOTIS lane log XBU0001R-20261226-005754-T1-3.LOG #2): after
its 34B, 315B at 027526B with A 004052B (the list: 12B, 0, 1, 100B), D 3, T 4, X 004056B gave the skip return with
A 0, D T X as loaded; inside it SINTRAN made a 61B of its own (P=065437B, A 065243B D 002000B T 1, back with the skip,
A 000500B T 7). The program then went on (345B, 113B, 345B, 104B, ...). MONLE's ERROR 31 with the same parameters
therefore depends on the program, not on the call alone: a reading, not checked, is that the call connects a LAMU
into the caller's address space and the probe's own code was under it. So the call is a real LAMU create and
connect; answering only its return (skip, A 0) without the LAMU behind it would be a shortcut, and it is not built.
XBU0001R still stops by name. To build it: carve what function 12B makes (the LAMU area, the 61B function, the
page-table entries it sets) and measure where the LAMU lands for XBU0001R (a memory dump after the call).

Measured 2026-12-14 as user TCP-IP (nd-lang lane2-commands/MT51.cmds, probes MONLF and MONLE, TCP-IP made with
CREATE-USER by SYSTEM, a background program on terminal 1; nd-lang docs/measurements/monb5-2026-12-14.md): function
12B with 0 0 0, 0 6 272B and 0 1 100B each gave 25B (YOU ARE NOT AUTHORIZED TO DO THIS) at P+1, cells unchanged;
(TCP-IP)TELNET-SERV-B05 printed `TN: MtResMb : 000025B: You are not authorized to do this`,
`--- TELNET-SERVER ABORTED ---` and `USER BREAK AT 12231B`. This is MLAMU's user check (carve "What it does" 3;
PASST 144037B, 2 = user SYSTEM in NPL 5P-P2-MON60.NPL). Built for function 12B in a background program of a user
other than SYSTEM and RT. Still open, each stops by name: the other checked functions (all but 10B, and 3 and 4
with Para3 0) for a user other than SYSTEM; user RT (its PASST not read); any checked function from an RT program
(frame word B+17B not read). TELNET-SERV-B05 of SYSTEM still stops at 12B 0 6 272B (handing out real memory
pages: the owner's question 4 in nd-lang docs/measurements/test-system-layout-2026-12-13.md).

Seen in the round logs 2026-12-28 (WSL `~/ts62-work/mon-logs`, MON lane high): every 315B call there is answered
from a measurement and none stops. OR-MAIN-EN-C00 (round 78, log 20261227-231339): function 4 on LAMU 133B, 271B
(probe M2LA). TELNET-SERV-B05 (round 79, log 20261228-104455) and XBU0001R (round 78, log 20261227-233535):
function 12B, 25B at P+1, the user check (MT51) for the user they run as in the round. Still open, each stops by
name: function 12B as SYSTEM (a real LAMU create and connect, new-planc question Q129), and the forms above.

## M115 - ND-100 forms of 67B, 217B and 325B (2026-12-10): built as measured; other devices, indexes above 377B, 325B with masks not measured open (open, 2026-12-10; MODE and batch jobs built 2026-12-23)

Measured on lane 2 with nd-lang probe MONLA (SYSTEM on terminal 1, private pack copy), nd-lang
`docs/measurements/moncall-217b-67b-325b-nd100-2026-12-10.md`. Built in the work parts
`mon_work_67B_OutBufferSpace`, `mon_work_217B_GetAllFileIndexes`, `mon_work_325B_BatchModeEcho`.

- 67B OutBufferSpace: T the device; skip with the free bytes in A: T 1 270B (184), the same right after
  output and later; T 3 (paper tape punch 1) 200B (128). T 0 and T 177776B: 240B at P+1. Here output is
  never queued, so the buffer is always empty and those are the answers. Stop by name: every other device
  (T 77B gave 270B on lane 2; which device it is was not found), a file number (open or not; the probe's
  row for an open file was made with T 177776B), the own terminal by its own number. The ND-500 form stays not implemented.
- 217B GetAllFileIndexes: A the file number, D a buffer for a remote name (not touched for a local
  file); skip with T the directory index (left byte) and user index (right byte), X the object index;
  132B for 0 and a closed number, 133B for 1, at P+1. Stop by name: an index above 377B.
- 325B BatchModeEcho: A the mask; back at P+1 always. Outside a job -1 gave 0, also straight after a
  mask 5 was set; a mask leaves A as loaded. Stop by name: the call inside a MODE or batch job; -1 after
  a MODE or batch job ran in the session; a MODE job started while a mask other than 0 is kept
  (MonSession.batch_echo_mask). What the mask does in a job was not measured. The ND-500 form is not built.
- 325B in and after a MODE job: measured and built (probe Q325 on lane 2 as SYSTEM, new-planc
  tools/image/nd100-probes/Q325.MAC and lane2-commands/Q325.cmds, 2026-12-23). At @: -1 0, 5 5, -1 0. Then a
  MODE job, with that 5 set just before (the job ran): -1 0, 5 5, -1 5. At @ after the job: -1 5, 5 5, -1 5. So a
  mask set at @ before any job is not read back, a job starts at 0 and keeps what it sets, and @ after it reads the
  job's mask.
- A second job, the masks and a batch job: measured and built (probe Q325E, lane2-commands/Q325E.cmds, 2026-12-23).
  Five MODE jobs in a row each read 0 first, also after a job left 1 or 4. In a job 1, 4 and 5 were read back (in the
  job and at @ after it); 2, 10B and 20B gave A as loaded, then read 0. In a batch job: -1 0, 4 as loaded, -1 0. The
  output of each job (CC lines and WHO-IS-ON to the terminal, the batch output file) was the same with every mask.
  Still stop by name: other masks in a job (3, 40B and up), masks other than 4 in a batch job, 325B at @ after a
  batch job in that session, and a mask at @ after a job other than the job's.

## M114 - The @ prompt's line editor (EDIT 026060): the 105th byte, the display form, the echo after CTRL-O, -P, -V, -X, -Z built as measured; lower case kept and the rest below open (open, 2026-12-10)

Measured on lane 2 at the @ prompt (nd-lang docs/measurements/at-prompt-edit-lane2-2026-12-10.md, sintranx
BUGS.md S65), built in src/support/mon_line_edit.c:
- The character read after CTRL-O, -P, -V, -X, -Z gets no echo from the terminal driver (old line ABCDEFG:
  CTRL-O D printed ABC, CTRL-P D %%%, CTRL-X D %%%%, CTRL-Z D ABCD, CTRL-V a A). The editor echoed it.
- The cut at index 150B is as in MONED (M112); CTRL-A and CTRL-Q after a cut print TOO LONG STRING first, then
  their own output (BELL or ^; _ CR LF); CTRL-K shares CTRL-Q's entry 026360. Built for any front end that
  sets MonLineEdit.cut_long (MONED does). A second cut in a line is now known even after the message
  (MonLineEdit.cut_done).
- The display form of CTRL-A, -Q, -W comes from bits 13 and 14 of the terminal type word (CTTYP, input
  datafield -17): 166147B gave BS SP BS, the word 103 and 0 did not. mon_edit_display_type; MONED sets
  MonLineEdit.display from the own terminal's type (mon_get_terminal_type(1)), VDUTT being shared code.
Tests: test_line_edit 11 checks failed before, 0 now; test_mon_handlers' MONED check of an unmeasured key
after a cut now uses CTRL-C.

Open:
- Lower case kept (ETCI 027160, terminal word 3 bit 5 and word -22 bit 7): TERMINAL-MODE YES and NO and the
  type word 166147B all gave upper case in the line; what sets word -22 bit 7 is not known. Upper case always.
- MONED: ndmonlib's terminal driver echoes every printing character after MON 3, also the one read after
  CTRL-O, -P, -V, -X, -Z; on lane 2 that echo was measured only at the @ prompt (no echo). Not changed.
- After a cut: control keys other than CTRL-A, CTRL-Q, CTRL-K, a second cut, a control key storing the
  byte at index 150B: not measured, stop by name (not_measured).
- sintranx's @ prompt does not set cut_long nor display from the type word yet (sintranx S65).

## M113 - 331B DiskMirroring and 205B from an ND-100 program: what is not measured (open, 2026-12-10; 205B function 0 built 2026-12-13)

331B (MSYSU) is built for a background program of SYSTEM only (mon_331B_DiskMirroring.c): A the
parameter list, the amount word zeroed, back at P+1 with A 106160B whatever the function (nd-lang
probes MONHA and MONGC on lane 2, docs/measurements/moncall-331b-205b-nd100-2026-12-10.md section 1).
In RP-P2-MSYSU.NPL a background program whose PASSTYPE is 0 gets NAUT before the function is looked
at; that 106160B is NAUT is read from that order, not from a symbol value.

Open, and stopped by name:
- 331B from an RT program, and from a background program of a user other than SYSTEM (PASSTYPE is
  not kept here). The 16 DIMIR functions themselves are never reached on lane 2 by such a program.

**2026-12-22, ER-S3WD-MANA-D01 is let through on lane 2 (open; ndmonlib's answer is wrong for it, and its reading of
106160B as NAUT is wrong).** The application lane: on sintranx the program gets 106160B from its 331B (A 66B, D 0, T
117000B, X 66B), prints it with 65B and ends; on lane 2 it goes on to its "WD-MAN: " prompt. Measured on lane 2 as
SYSTEM, one session: PMONHA (rows a to e, row e with the program's registers) gave 106160B each time; then
ER-S3WD-MANA-D01 passed 331B (the ERS watchdog printed WARNING 1170B:1B "SEC number has been reported for which no
SSI is defined, SEC 117000B"); then PMONHA again gave 106160B.
Then the nd100x debugger, stops in MSYSU (L entry 132567B, NDInsight SINTRAN/OS/31-MON-CALL-HANDLER-TABLE.md). The
test is at 132602B-132611B: LDA I 135 (BACKGROUND), JAZ; LDX 134 (BFIELD); LDA ,X -141 (PASSTYPE); JAF to 132612B;
else LDA 132 (NAUT), STA ,B 12 at 132607B. For every PMONHA row and for ER-S3WD-MANA-D01 the stops read BACKGROUND 1,
BFIELD 144200B, PASSTYPE 2, and 132607B was never reached. So both programs pass the rights test, and the 106160B
that PMONHA gets comes from a later step of MSYSU, not from NAUT. A third run stopped at ILFNC (132645B LDA 101):
every PMONHA row reached it, and A was 106160B after it, so 106160B is UKFNC, the illegal function. The code at
132620B-132623B takes the function word (LDA ,B 20), SAT 17, and goes to ILFNC above 17B; the jump table's entry
for function 0 (132625B JMP 20) goes there too. PMONHA's lists held the function as a value, which SINTRAN reads as
an address, so its functions were other words. Built: function 0 or above 17B gives 106160B; functions 1 to 17B
(the DIMIR functions) stop by name, so ER-S3WD-MANA-D01 (17B) now stops by name instead of getting a wrong answer.
Still open: what the DIMIR functions do (ER-S3WD-MANA-D01's 17B reported SEC 117000B to the ERS watchdog).

**2026-12-22, function 17B built for 2 words (ndmonlib 1495fd0).** The nd100x debugger on lane 2, ER-S3WD-MANA-D01's
call (A 66B, T 117000B, amount word 2): stops at D9FLE 132720B, FIN 132723B, OUT2 132724B (MIN ZPREG) and OUT1
132726B, with A 0 at OUT2 and OUT1. Built: the amount word set to 0, A 0, the skip return (the YAML return form is now
skip_on_ok). Another word count still stops by name: D9FLE refuses a count above SYUWL (UKPAR), and SYUWL is not
known here.

**What 17B hands on, and what prints the warning (carved 2026-12-22; open, nothing more built).**
- Read in RP-P2-MSYSU.NPL (an older revision than L; L's DFLEA is at 132767B, SYMBOL-2-LIST): D9FLE is
  `CALL DFLEA; GO OUT1; GO FIN`. DFLEA reads D3 (the amount word) words of the user's parameter array one at a time
  (R1USR) into PARAM in the MSYSU work area, then `CALL 9FLEA` with the two words that follow it, PARAD (the address of
  PARAM) and NWORD (the count). Its return skips, so FIN gives A 0.
- 9FLEA's own code is not in the NPL tree (NDInsight SINTRAN/NPL-SOURCE/NPL). SYMBOL-1-LIST puts 9FLEA at 012315B
  in L07 next to 9FLEX 012074B, 9FLEB 012243B and 9FLER 012325B. MP-P2-DIMIR.NPL (DMEMS) calls
  `9FLEX(ERMSA,3)` with the comment "SEND ERROR MESSAGE THROUGH 9FLEA", so 9FLEA is where error messages to ERS go.
  NOT VALIDATED: whether 9FLEA is a routine or an RT program's description. The 044-S3IDPIT carve shows zero words
  at 012315B, which fits a description better than code. A debugger stop at 133024B, the call site L pointed at,
  caught other code (B 4004B), so the call itself was not caught.
- The texts are not in SINTRAN's own segments. They are in the ERS watchdog's data, segment 116 S3SERWD ("Save of
  ERS Watchdog data") of the L-VSX-500 carve, from word 154047B on: "$WARNING * 1170B:", "ERS3WD",
  "ERS/SINTRAN III Watchdog", "SEC number has been reported for which no SSI is defined", "SEC.....", and the next
  messages ("SEC number has been reported which is not defined", "Protocol error when reading internal device").
  The watchdog's code is segment 114 S3SERWC / 115 S3IERWC ("ERS Watchdog program"). The routine that formats and
  prints the warning is not carved.
- Where it goes: on lane 2 the warning came on the console, and the program also ran on the console (terminal 1),
  so the run cannot say whether ERS prints on the console or on the caller's terminal.
- Printing it would need an ERS watchdog in ndmonlib: a new service that keeps the SSI table and the message texts.
  Put to Ronny as Question 39 on nd-lang's plan page (docs/measurements/test-system-layout-2026-12-13.md); not built.

**2026-12-27, 331B from SINTRAN's own start-up RT programs (lane 2 boot 493, row MHR37, debugger; WSL
~/mlow-keep/b493-emulator.err lines 92-105, 4199-4228, 4834-4863, and b493-dbg.txt; open, nothing built).** Four 331B
calls came during start-up, before anyone logged in, all back at the skip return with A 0 and D T X as loaded:
- call 1, P=004076B (A list 004057B): skip, A 0. Its function word was not read (the stop had the wrong page-table
  filter).
- call 2, P=004204B (A list 004127B, X 125674B, B 126514B): function 16B (the word read at MSYSU 132621B). Skip, A 0.
- call 3, P=113127B (A list 031535B, D 1, T 2, X 031550B, B 031726B): function 17B. Skip, A 0. The console then printed
  "WARNING * 1050B:35B * ... * PROMAN.113127B / Processor Manager - PROMAN / No domino controllers found in system".
- call 4, P=030212B (A list 030177B, D 32B, T 3, X 7, B 030156B): function 17B. Skip, A 0. The console then printed
  "INFO * 1012B:0B * ... * MTSERV.30212B / MTAD Server / MTAD server initiated and started".
The program name and address in each message are the caller and its 331B's P, so function 17B (D9FLE, DFLEA, 9FLEA
above) is how these programs hand a message to the ERS watchdog, which prints it on the console. That matches
ER-S3WD-MANA-D01's 17B and its WARNING 1170B:1B. The 16B function's effect, and the words of all four parameter lists,
were not read (the lists sit in the callers' page tables, and the reads went through page table 8). This adds no
buildable case: an RT program's 331B still stops by name, and an answer for 17B would need the ERS watchdog (Question 39).

205B (DEBUG, 025-S3IRPIT 105075B): function 0 and functions above 17B are built (below).
Measured 2026-12-13 on lane 2 with DAP breakpoints in the worker while DEBUGGER:PROG ran (NDInsight
tools/sintran-segment-carver/versions/L-VSX-500/re/mon-analysis/205B-Debug/README.md, "Measured on
lane 2"): B points at the caller's saved registers, the function code is the caller's T (B+11, ZTREG),
not A; function 0 raises the saved P by one (return at P+2) and changes no other saved register.
The ERROR 14 AT n; OUTSIDE SEGMENT BOUNDS, PAGE NO. 100 comes after the call, at the return address:
page 100B is page table 1, page 0, the page the program ran from before the call. That fits the
older probes (nd-lang docs/measurements/moncall-331b-205b-nd100-2026-12-10.md section 2): T 0 faulted
at the MON + 2, T 3 at the MON + 1, T 374B (above 17B) came back at P+1 with no fault.

Why the fault (carve section "Why page 0 is gone", the L07 bytes read against the NPL source
RP-P2-MONCALLS.NPL GETDSEG, another version with the same step order): function 0 puts the debugger
data segment SGNUM + slot (1063B for slot 1) into word 14B of the program's RT description (ACT1SEG,
through 4735B M1MEXY) and keeps the old segment in OLDSEG. A program started as DEBUGGER:PROG runs
from that old segment, so after the call its page 0 lies in no segment it has.

Built 2026-12-13 (src/handlers/mon_205B_Debug.c, YAML 205B_Debug.yaml in both copies, return form
skip_kept): function 0 takes debugger slot 1, makes 1063B the program's first active segment
(MonProgram.debug_act1seg), takes the old first segment's pages out of page table 1 through the
page-table hooks, and returns at P+2 with no register changed; a function above 17B returns at P+1.
The run library (nd100x nd100_run.c) gives the page fault that follows to mon_nd100_page_fault: a
fetch on page 100B (page table 1, page 0) lies in no active segment, so the program ends with
"  ERROR 14 AT <P>; OUTSIDE SEGMENT BOUNDS", "PAGE NO.:     100" (the ERDB bytes). Tests:
test_mon_handlers test_nd100_205B, nd100x run_end_tests debug_call_error14.

Built 2026-12-14: two debugger slots. Lane 2 (nd-lang lane2-commands/LB7S.cmds,
docs/measurements/lane-b-round7-2026-12-14.md section 3): DEBUGGER on terminal 1 and on terminal 39, then
again on each, all four ERROR 14 AT 7, so the second terminal got a slot while the first still held one.
NPL GETDSEG searches slots 1..MXSDB-1 (slot 0 is the RT debugger's) for RTREF, then for a free one, and
RELDSEG (function 5) is the only place a slot is freed: not the end of the program. PH-P2-OPPSTART.NPL
051206B lowers MXSDB at start to 9SGNU/5SEGSIZE - SGNUM (10720B/10B - 1062B = 10B with the L07 symbol
values) when that is smaller, so at most 7 slots by the NPL source (not read in the L07 bytes); the word
itself was not read. Test test_mon_handlers
test_nd100_205B_slots.

Still open, and stopped by name: functions 1-17B; function 0 from an RT program; a third debugger
slot (two measured; MXSDB, the word at 5114B, not read); after function 0, a fault on any page but 100B, or a data
fault (which pages segment 1063B covers on the lane-2 pack was not read); the last error that
ERROR 14 leaves for 321B function 7 (not measured: the next program's function 7 stops by name); the
error-device report of ERROR 14 (15B:16B, "Outside segment bounds", "Page number...100B", measured,
not written, as M105).

F32-MAC-1628C:BPUN makes no 205B of its own: its preamble is the paper-tape bootstrap that S3CP starts
at 0 (as MAC-1415C, nd-lang bpun-start-s98-2026-12-13.md section 3) and the word 153205B is nowhere in
the file. Its 205B at P=5 is the code that was in memory at 0.

## M112 - 1B on device 0 from an ND-100 program after the command line: SINTRAN III's MONED reads the next line; the unmeasured cases of ESCAPE and of a long line stop by name (open, 2026-12-09)

SINTRAN III VSX/500 L does not hand device 0 to the terminal once the command line is read: it
runs MONED (013-S3SCP 026056B, the @-prompt line editor EDIT entered with T 1) on the program's own
RT description. MON trace of COS-CONN-TO-E02 at its C-T: prompt on lane 2 (nd-lang
docs/measurements/cosmos-ct-echo-xfm2p-lane2-2026-12-09.md section 6): the program's 1B with T 0,
then 4B A 1 T 1, 3B A 1, 1B T 1 for each byte typed, 2B of 215B and 012B at the RETURN; the program's
1B calls then gave the line from its first byte, upper case, with an even-parity bit. Typed in lower
case, the echo kept lower case and the program got upper case. Carve: NDInsight
tools/sintran-segment-carver/versions/L-VSX-500/re/command-processor/S3CP-PARSER/EDIT.md, TCI-ETCI.md.

Fixed 2026-12-09 (mon_1B_InByte.c moned_read_line): before, device 0 read the terminal byte by byte
with the program's own settings, so no CR LF was printed after the line (HELP,,, then the answer on
the same line in sintranx) and lower case was given as typed. Test test_nd100_device0_line_reader.

Fixed 2026-12-09, the control keys: MONED runs EDIT's own port, src/support/mon_line_edit.c, the one
sintranx's @ prompt uses (moved from sintranx with the owner's permission), on the session's one old
line (MonSession.line_edit), as SINTRAN III does: on lane 2 CTRL-D as the first key at C-T: copied the @
line that started the program. Every key of EDIT.md section 3 measured inside COS-CONN-TO-E02's
device-0 read on lane 2 and byte-equal in sintranx (nd-lang docs/measurements/moned-keys-lane2-2026-12-09.md).
Tests: test_line_edit (the keys, moved from sintranx), test_nd100_device0_line_reader (CTRL-B and CTRL-H
against the old line, CTRL-D copying the @ line, CTRL-A; it checked before that CTRL-B stops by name).

Fixed 2026-12-10, ESCAPE and a long line, measured on lane 2 at COS-CONN-TO-E02's C-T: (nd-lang
docs/measurements/moned-long-line-escape-lane2-2026-12-10.md). ESCAPE while MONED reads: lane 2 printed
the typed bytes, then the CR LF and @ of every program end, no USER BREAK AT; built in mon_1B_InByte.c
moned_escape, through the terminal driver's ESCAPE step 104B's wait uses (mon_console_poll_user_break),
the program ends as at MON 0B (mon_end_program). A line reaching index 150B (CWRIT 027257): the typed
byte at index 150 (the 105th) is cut and the line starts again; the message TOO LONG STRING (CR LF before and after it) is printed at
the line's end before RETURN's CR LF (105 X, then Y, Z, RETURN typed one by one: the program got YZ); a
RETURN as the 105th byte prints CR LF, the message, and gives an empty line. Built in
src/support/mon_line_edit.c behind MonLineEdit.cut_long, which MONED sets and clears (the @ prompt keeps
its refusal at 103 characters: not measured there, sintranx S65). Test test_nd100_device0_line_reader:
4 checks failed before, 0 now.

Fixed 2026-12-10, a line sent in one piece (nd-lang BUGS.md P44): lane 2 echoed all of 110 characters and
RETURN sent at once at COS-CONN-TO-E02's C-T:, then TOO LONG STRING, and the program answered Illegal
command (nd-lang docs/measurements/moned-keys-lane2-2026-12-09.md section 4). Here mon_tin_arrive moved
every byte a typed console held into the terminal input buffer at the next monitor call or ESCAPE poll, so
the 72-byte buffer (type-ahead, measured on lane 2) filled before MONED read a byte, and the rest and the
RETURN were thrown away. MONED waits for each byte and takes it as it comes, so while it reads
(MonSession.moned_on) mon_tin_arrive leaves the bytes in the console and MONED's read takes them one at a
time; the 72-byte limit holds as before for bytes typed while no read waits. sintranx built with this
ndmonlib, the same 110 characters and RETURN through the MCP terminal_send tool: 110 X, CR LF, TOO LONG
STRING, CR LF, CR LF, then the program's CR LF and Illegal command, as on lane 2. Test test_nd100_device0_line_reader: 1 check
failed before, 0 now.

Open, and stopped by name:
- ESCAPE while MONED reads with a 300B escape handler on: not measured.
- After a cut at index 150B: a control key other than CTRL-A, CTRL-Q, CTRL-K before RETURN (the first two
  measured at the @ prompt, CTRL-K their shared entry, M114), a second cut in the same line; and a control key (CTRL-C, CTRL-D, TAB,
  ...) storing the byte at index 150B: not measured.
- Not built, no stop possible here: after AB then ESCAPE at C-T:, lane 2 answered a RETURN alone at the
  next @ with AMBIGUOUS COMMAND (after ESCAPE as the first key, nothing); why is not read.
- The lower-case bits of the terminal record (word 3 bit 5, word -22 bit 7) that make ETCI keep
  lower case: not modelled, as in mon_s3cp.c; upper case always (M114).

## M111 - 54B DeleteFile: the open cases (open, 2026-12-09; the empty name built 2026-12-11)

Built 2026-12-09: the ND-100 form of 54B (X the name, the skip return, the error in A at P+1)
and, in the shared delete routine mon_file_delete (54B and DELETE-FILE), 105B for an open file,
070B for an own file without D access, 021B for '#' in a name. Measured on lane 2 with nd-lang
probe MOND5 as SYSTEM and as LANE2 and with DELETE-FILE at the @ prompt
(nd-lang docs/measurements/moncall-54b-nd100-2026-12-09.md).

Open, and stopped by name:
- An empty name (the text `'` alone): built 2026-12-11 for the ND-100 form. nd-lang probe MONE6 on
  lane 2 (`docs/measurements/moncall-54b-nd100-2026-12-09.md` section 5): 057B (AMBIGUOUS FILE NAME)
  when SYSTEM is logged in; 056B (NO SUCH FILE NAME) for LANE2 with 0, 1 and 2 files and SCRATCH with
  41, also with SYSTEM's copy of the program. The logged-in user decides; which part of SINTRAN's
  name scan does it was not carved. Still stopped by name: an RT program, and the ND-500 form (not
  measured).
- A file that is open and has no D access for the user: which error comes first was not measured.
- Not measured, so not known: an RT program's delete (the manual: user RT's directory access),
  a friend's file, the pages of a file with pages (only 0-page files were deleted on lane 2).

## M110 - 200B XFM2P on the ND-100: X of a local open port, and port field 0 (fixed, 2026-12-09)

nd-lang probes MONMP and MONMQ on lane 2 (SINTRAN III VSX/500 L on nd100x, ND-100 background program of SYSTEM;
nd-lang `docs/measurements/cosmos-ct-echo-xfm2p-lane2-2026-12-09.md`): XFOPN, XFP2M of the port, then XFM2P (T 26B,
A D the magic number) came back at P+1 with T 1, A the port, D 144B (the system) and X 000331B, both with X 0 and
with X 12345B loaded. This library gave X 177776B, the value G513K measured through the ND-500 door 513B.

What 331B is, from the carved kernel routine MFM2P (XMSG-KERNEL-L03 126774B-127046B; NDInsight
`SINTRAN/XMSG/DOC/XMSG-MAGIC-NUMBER-LAYOUT-CARVED-2026-07-26.md`): for a local port it stores in the X slot of the
caller's registers (the word of the port block at 2 minus the word at 004020B) / 26B, the RT index of the port
owner's RT description: (BAK01 023337B - DUMMY 012071B, L07 SYMBOL-2-LIST) / 26B = 331B. A port block word 2 of 0
gives -2 (177776B); a remote system -1. Port field 0 stores -1 in X, A 0, D the system, status 3: nd-lang probe
MONMR on lane 2 gave T 3, A 0, D the system, X 177777B for A 144B D 1 X 12345B, A 144B D 0, A 145B D 1 and A 0 D 1
(section 3 of the same file), and X 331B again for the open port.

Fixed: XFM2P gives X = (the owner's BAKnn RT description address - 012071B) / 26B for a port opened by an ND-100
background program, 177776B for one opened through the ND-500 door (XmsgPort.opened_nd500, set by
mon_xmsg_nd500_door), and T 3 A 0 D the system X 177777B for port field 0. Still stopped by name: system 0 with a
port field, and a local port whose owner is not a background program with a known BAKnn address (an RT program).
The carve gives T 2 when bit 6 of the port block's word 1 is set (a privileged owner); not measured and not kept,
so every local port gives T 1. Test `calling` (MONMR): 5 checks failed on the code before, 0 now.

## M108 - 215B GetObjectEntry of a closed file: built for SYSTEM; other callers and open files not as SINTRAN (open, 2026-12-09)

Measured on lane 2 as SYSTEM with nd-lang probes MONWE rows a to d and MONWH, nd-lang
`docs/measurements/nd100-calling-forms-batch4-2026-12-09.md` sections 2 and 7: object 400B and 777B give 305B
(Object index too large); an index past a user's last file, a user with no files, a user index with no user
and directory 1 give 247B (Object entry not used); a file gives its 64-byte entry, to SYSTEM also of a file it
has no access to (RONNY's TEST:SYMB, access 1777B). In each error case the buffer is not written and D T X are
as loaded.

Built (`mon_file_object_entry_at`, the file layer): the entry is `closed_entry`'s, the same routine that makes
the COSMOS file server's directory walk entry (`mon_file_walk_entry`, M90), so 215B and the walk agree on every
word but one. Test `test_mon_handlers` `test_nd100_215B`: 9 checks failed on the old handler, 0 now.

Not as SINTRAN, or not measured:
- The file pointer's low 16 bits (bytes 62-63): on lane 2 the file's place on the disc (000001B, 000100B,
  045570B, 043260B, 041535B); a host file has none, so 0 is given (the walk entry gives 78DAh, as the real
  servers sent). Settled, not open: the owner decided on 2026-12-09, for the COSMOS file server's directory
  entry (M90, *Directory entry*), that SINTRAN's internal disc and table addresses are given as zeros for
  host files; the client reads none of them (NDInsight
  `SINTRAN/XMSG/DOC/CARVE-FA-GETDIRENTRY-CLIENT-USE-2026-12-09.md`). The same holds for this word: 0 stays.
- An index with no file below the user's last one gives 247B by the manual's name of the code ("Object entry
  not used"); no such gap was on the pack.
- Stops by name: a caller other than SYSTEM (only SYSTEM was measured; the manual: a user with read or write
  access gets the entry too), a directory index above 1, a file that is open now (header bit 14 and the open
  counts of an open file were not measured for 215B).
- The ND-500 entry stops by name (no ND-500 form measured; it gave -1).
- A file open for writing: built for the sizes probes M215D (boot 11b: 0, 3, 2048 and 2049 bytes) and M215E
  (boot 226, 2026-12-26: 2050, 4096, 4097, 6145 and 10241 bytes written to a new file; still 1 page and
  177777B 177777B, then 6 pages and 024000B after the close) measured. The app lane's m20 dry run stopped on
  IN-FORT-XX-K02:LOGG (installer log line 8964, P=074247) at these sizes. Still stops by name: a new file past
  10241 bytes, and a file that had pages at the open and was written past them.

## M109 - SET-FILE-ACCESS: built at the @ prompt and from an ND-100 program; a parameter left out from a program not built (open, 2026-12-09)

Measured on lane 2 (nd-lang `docs/measurements/set-file-access-2026-12-09.md`: commands SFA1 as LANE2 and SFA2 as
SYSTEM at the @ prompt, probe MONSF through 70B as SYSTEM). Built in `mon_command_line.c` (row SET-FILE-ACCESS); the
file work is `mon_file_set_access_letters`, shared with 237B SetFileAccess. The 16 installation programs pass
`SET-FILE-ACCESS (SYSTEM)X-COM-36:MODE RWACD,RWACD,RWACD` on their own MODE file, open for write.

Still open, each stops by name:
- through 70B, a parameter left out: SINTRAN asked `OWN ACCESS (R,W,A,C,D IN COMBINATIONS OR N): ` at the terminal
  and took the answer typed there (MONSF 12); a program door here cannot ask;
- an empty file name, a name in quotes.
Measured 2026-12-23 at the @ prompt (nd-lang commands SFX1, section 7 of the page above), files of LANE2:
SFX1:DATA public NONE / friend RWACD / own RWACD, SFX2:DATA RWACD all three. LANE3 (not a friend) on SFX2 R,R,R:
kept, read back READ / READ / READ - built. LANE3 on SFX1: NOT DIRECTORY ACCESS - built. SYSTEM (not a friend) on
SFX1 N,R,RWA and RWACD,N,N: NOT DIRECTORY ACCESS, unchanged. But through 237B the Ada installer, as SYSTEM, took the
skip on (ADA-COMMON)X-COM-SCRATCH--X:0123, ADA-COMMON having no friends and a default of public R (the file's own
word not read at first). Then the door was found to decide: the application lane read that file at a breakpoint
before the 237B (public R, ADA-COMMON with no friends) and RWACD on all three after it; and MONGA row n (nd-lang
moncall-334b-237b-nd100-2026-12-10.md) had already had SYSTEM's 237B take the skip on (RONNY)TEST:SYMB, public
NONE, RONNY with no friends. Built: 237B by SYSTEM on another user's file sets it; the command by SYSTEM on a file
whose tier for SYSTEM is NONE gives 070B. Still a stop by name: the command by SYSTEM where that tier is not NONE;
the word after MONGA's 237B was not read back (only the Ada one was).
Not measured, inference in the code: whether the letters or the file are looked at first; a sixth parameter and
more (the @ prompt reads as many as it has questions, as S3FS CLPAR does); the 70B door at an ND-500 program.

## M107 - XROUT kept a letter it stopped on: every later XROUT letter on the same system stopped (fixed, 2026-12-09)

When `mon_xrout_serve` stops by name on a letter (a service or case not measured), the letter stays XROUT's
current one, and `mon_xmsg_route_take` refuses every new letter while it is there. Until this fix the letter
also stayed after the program that sent it had ended, so each later program that wrote to XROUT stopped with
`XROUT: still holds a letter it could not answer` until sintranx was started again. Seen on 2026-12-09 (nd-lang
`docs/measurements/xrout-held-letter-2026-12-09.md`): 12 programs after DS-SERVICE-C02 in one sintranx.

Why the letter was held (c7a50f7, 2026-12-04): XROUT takes one letter at a time, and a letter it cannot serve
is not given a made-up answer. That still holds while the program runs; the stop by name ends it.

What SINTRAN does at a program's end, measured on lane 2 with nd-lang probes MONZJ then MONZI (nd-lang
`docs/measurements/xmsg-release-at-program-end-2026-12-09.md`): MONZJ opened a port, took a 2000B buffer, sent
the XSGNI letter to XROUT secure, and ended by MON 0, and in a second run by ESCAPE, without reading XROUT's
answer. Each following MONZI got the same port (11B) and the same element (XFGET A 161616B), and XROUT answered
it as usual. Real XROUT answers at once (MONXE: the answer was there at the sender's next call), so the answer
sits on the sender's port and goes when the program's ports close (MONXJ M).

Fixed: `mon_xmsg_task_end` first frees the letters the ending task sent to XROUT that XROUT has not answered -
the one it holds after a stop by name and any queued behind it - as the unread answer went on lane 2; then the
task's messages and ports as before. What the refused service would have done besides answering is not done
(the stop named the service). Test `test_xmsg` `test_xrout_program_end`: 4 checks failed before the fix, 0 now.

Not measured: ABORT from another terminal (only MON 0 and ESCAPE were run), and an RT program's end.

## M105 - 241B NewUser with a project password: built with no background accounting; accounting started not measured (open, 2026-12-09; RT and ND-500 built 2026-12-22)

Measured on lane 2 with nd-lang probe MONNP, nd-lang `docs/measurements/moncall-241b-project-password-2026-12-09.md`:
with no background accounting (no `PROJNAM:DATA` on the pack) the project password in T is not checked; XYZ,
40 letters, an empty text and T the same address as X (17 installation programs call SYSTEM to SYSTEM so) gave
the answers of no project password. Built: the project password is read and not checked. After a NewUser from
SYSTEM to RT, a NewUser to RONNY was taken (skip, A 0); built for a caller that is RT by a NewUser from SYSTEM.

Open:
- Background accounting started (INIT-ACCOUNTING, START-ACCOUNTING, `PROJNAM:DATA`): a right and a wrong project
  password and the error code (the manual's error list has 321B Wrong project password). ndmonlib has no
  background accounting, so the case cannot happen here yet; when accounting is built, 241B must be measured
  with it first.
- A program logged in as RT: built 2026-12-22 (nd-lang lane2-commands/M2NUR.cmds, probe M2NU run as RT on lane 2):
  RONNY skip A 0, RT skip A 1, RON skip A 0, SYSTEM 025B (with SYSTEM's right word; a wrong word not measured).
- From an ND-500 program: built 2026-12-22 (nd-lang probe M2NY, a direct call by SYSTEM, the name and project
  password as descriptors, calling.nd500 now in the YAML): NOSUCH W1 047B, RONNY with word 1 060B, SYS 0 and the
  type 2 in all 32 bits, RONNY 0 with type 0, then SYSTEM by RONNY 025B; nothing written on an error. Through
  MON-CALL-LIB (#MON_P) not measured.

2026-12-22, measured on lane 2 with nd-lang probe M2NU (as SYSTEM, password word 0, T XYZ'), and built
(test_sessions; four rows failed before): RON' gave RONNY and SYS' SYSTEM (skip, A 0 and 2), PACK-ONE:RONNY' RONNY,
R' (the start of RONNY and RT) 045B; RT after a NewUser to RT asking for SYSTEM: skip, A 2, the user SYSTEM.
(PACK-ONE:RONNY)' gave 021B. Built 2026-12-27 from the carve: SUSCN (L07 006-S3FS) copies the name (031075B,
called at 106412B) and calls FLPAR 046231B with A 043334B, kind "SU" (106416B-106420B), the same call 213B makes
(105102B-105104B); every byte outside letters, digits, "-", "'" and ":" gives 021B at P+1 (one helper,
mon_flpar_user_byte, for both calls). 241B has no REMCH step, so "." gives 021B too (carve, not measured).

## M105 - ND-100 forms of the fourth batch (2026-12-09): 142B, 134B, 140B, 237B, 274B, 244B built; 215B in M108 (open, 2026-12-09)

Measured on lane 2 with nd-lang probes MONWE, MONWF and MONWG (user SYSTEM on terminal 1), nd-lang
`docs/measurements/nd100-calling-forms-batch4-2026-12-09.md`.

- 142B ToErrorDevice from the ND-100: the program ends with CR LF, `  ERROR 00 AT     10; ILLEGAL MONITOR
  CALL`, CR LF, `    142`, CR LF, CR LF (the address after the MON). The report SINTRAN then writes on the
  error device (`ERROR   * 15B:0B * <date> * BAK01.10B`, `SINTRAN III Runtime System`, `Illegal monitor call`,
  `Monitor call number...142B`): built 2026-12-23 for every ILLEGAL MONITOR CALL end (142B, 105B, 124B, 125B,
  212B, 342B), left for the host to print after its @ as for 65B (mon_illegal_call_report). Lane 2 gave the same
  block for 105B from UE-PSERVER-C03 on terminal 1 (`BAK01.146252B`, `Monitor call number...105B`, printed on the
  console after the @). Another error device than 1, an RT program and a program with no background program
  stop by name: not measured.
- 134B ExitRTProgram from the ND-100: the program ends with CR LF, `USER BREAK AT      12B`, CR LF (AT,
  then the address after the MON in 8 characters). The ND-500 entry gave -1; it now stops by name.
- After a 142B or a 134B end, the next program's 321B function 7 stops by name (not measured).
- 140B ReservationInfo from the ND-100: A a list (device, part), P+1 with the status in A; the same
  code as the ND-500 entry (device 1 023337B, 777B 177777B measured from the ND-100).
- 237B SetFileAccess from the ND-100: X file, T public, D friend, A own; skip, the code in A. Stop by
  name: a text with no apostrophe in its bytes, or a byte with bit 7 set.
- 274B GetFileIndexes from the ND-100: X the name; skip, A the object index, D the next version (the
  same: one version a file), T directory and user index. A user part with the user's whole name, another user's
  file too, built 2026-12-17 (nd-lang probe MFIX, `274b-ssy-lane2-2026-12-17.md`; SSY-SERVER-A05 gives
  (ND-OPERATIONS)SSY-SYSF-A05:DATA). Stop by name: an abbreviated name or user, a directory part, a version, no
  type when NAME:SYMB is there. The ND-500 entry gave -1; it now stops by name.
- 215B GetObjectEntry from the ND-100: built for a closed file, 247B and 305B (M108).
- 244B GetDirEntry from the ND-100: built for directory index 0 as the owner decided (2026-12-09):
  the entry is the one the COSMOS file server sends for a remote GetDirEntry (M90), made by one
  routine for both, mon_file_directory_entry - the name PACK-ONE' in words 5 to 9 as lane 2 gave,
  0 in the head words and in the object, user and bit file pointers, the free pages (a 1 GB ceiling
  less the pages of the host files) in words 19 and 20; A 1 as lane 2 gave for PACK-ONE. Not as
  the real pack: the head words (150004 001100 0 002500 0 on lane 2), the pointers and the page
  count. Other indexes built 2026-12-11 (nd-lang probes MONRH, MONRI on lane 2): 1 to 55B skip,
  A 1, 25B words of 0; 56B to 77777B P+1 with 174B; bit 15 set P+1 with 021B. Stop by name: a root
  whose pages cannot be counted or pass the ceiling. The ND-500 entry gave -1; it now stops by name (no ND-500 form measured).
- Not done: 315B LAMUFunction (TELNET-SERV-B05, XBU0001R), not measured.

274B on the names the programs give (nd-lang probe M2FI, lane 2, 2026-12-22, as SYSTEM): (SYSTEM)FLOPPY-4',
(SYSTEM)MAG-TAPE-0' and (SYSTEM)MAG-TAPE-4' (the backup programs) 056B; (RT)SSY-SYSF-A05:DATA' 073B, a user with no pages,
as ND-OPERATIONS in the sintranx root (SSY-SERVER-A05); (RONNY)ZZNOFIL:DATA' 056B. ndmonlib gave the same
(`test_mon_handlers`, passed with the code as it was).

274B with the main directory named (2026-12-23): INSTALL-ADA-A00 on sintranx as SYSTEM stopped by name at P=053355
on "(PACK-ONE:ADA-COMMON)X-COM-SCRATCH--X:0123'", the file it had just made with 221B and set with 237B. Lane 2,
the same call and registers (application lane, ~/app-l2/ada6/emulator.err): skip, A 0, D 0, T 000012B, X as
loaded. T is directory 0 and user 12B: 213B, called just before, gave T 000012B for ADA-COMMON. A second make of
the file later gave A 1, D 1, T 000012B; its 221B had D 005001B where the first had 005000B. Built: the whole
main-directory name before the user is taken as if it were not there (mon_file_indexes_of_name, mon_directory_find);
a short directory name or another directory still stops by name. Test: "(PACK-ONE:USER)NAME:TYPE" in
`test_mon_handlers`, failed first. Not checked: that ndmonlib gives object index 1 to the file made the second
time, as lane 2 did (that is the object-index list in USERS.JSON, not 274B).

## M104 - ND-100 forms of the third batch (2026-12-09): 152B, 250B and 254B built; 60B and 347B not measured (open, 2026-12-09)

Measured on lane 2 with nd-lang probe MONWD from terminal 1 and from telnet terminal 39, nd-lang
`docs/measurements/nd100-calling-forms-batch3-2026-12-09.md`.

- 152B GetRTName from the ND-100: A a list, word 0 the address of the cell with the RT description
  address (0 the caller); back at P+1 with the name in T A D, six bits a character, last character
  lowest. Built for 0 and for the address of a background program BAKnn or of an RT program in
  ndmonlib's own table. Stop by name: an address of no program, a name of 7 characters or with a
  character outside 041B-137B (none measured).
- 250B GetDefaultDir from the ND-100: X the name; skip, A the user index, T the directory index; 047B
  for no such user, 073B for RT. Stop by name: a user in a directory other than 0, a name with a
  directory, a remote system or a colon, no apostrophe in 16 bytes, a byte with bit 7 set.
- 254B GetErrorDevice from the ND-100: A 1, D the RT description of terminal 1's background program,
  T X as loaded, P+1, from terminal 1 and terminal 39. With nobody on terminal 1 (measured 2026-12-13 from
  terminal 39 after terminal 1 logged out, nd-lang `docs/measurements/moncall-254b-no-user-on-1-lane2-2026-12-13.md`):
  A 1, D 0, P+1; built. Stop by name: the error device set to another device.
- 152B, 250B and 254B from the ND-500: no form measured; each stops by name (they gave -1 before).
- 60B N500M (8 programs: ND-500-MONITOR, ND-500-MON-J04, NFS-PLACE-*, SYSTEM-CONFIG, OEP-PERFO-A00)
  is the ND-500 control interface, 67 functions through a parameter list; not measured, no form.
- 347B NucleusFunction (5 programs: ECHOUD, ECHOPL, ECHOMA, FINGER, TCCOM): ND-100 form built 2026-12-13. The
  worker is SERVE 047072B (NDInsight carve domino-nucleus-io/a-snucl-enkic.txt); with no NUCLEUS server running
  (word 1 of datafield 125153B is 0) it puts 101025B NNOTI into A and returns at P+1, as nd-lang probe R21B gave on
  lane 2 for T 1, 44B, 2 and 100B (A 0; 230B in the same run gave the escape character, so the carve folder's
  name MGDAE is wrong). Test in test_mon_handlers (four checks failed first). Still open: the ND-500 door
  (5SERVER, ENUCL 050123B) stops by name; ndmonlib has no NUCLEUS server.

## M103 - ND-100 forms of the second batch (2026-12-09): 327B functions 1, 2 and 3 built; 152B, 250B and 254B measured, not built (open, 2026-12-09)

Measured on lane 2 with nd-lang probes MONWA (two runs), MONWB and MONWC, nd-lang
`docs/measurements/nd100-calling-forms-batch2-2026-12-09.md`.

- 327B from the ND-100: T the function, A the file number, skip on success, the code in A at P+1. Built:
  functions 1 and 2 on an open disk file (2 gives the block size in words, 400B, measured only at the first
  size of 512 bytes; another size stops by name), 132B for A 0, 132B/133B below 100B by
  `mon_logical_device_defined` (function 2), 132B for a file number not open (function 2). Function 3 on an
  open disk file built 2026-12-11 (MONWA row i): the full name and the apostrophe byte by byte at X, the next
  byte kept, A as loaded (YAML FileName, io O). Stop by name: function 3 on anything but an open disk file,
  function 4 and up, function 1 on anything but an open file or 0.
- 254B GetErrorDevice: from terminal 1, A 1 and D 023337B (BAK01, the same as 30B), T X as loaded, P+1. From
  another terminal not measured, so no form was added: the 6 programs (XMSG-XROU-*, DS-SERVICE-C02, ENNS0-LNK)
  still stop.
- 250B GetDefaultDir, X the user name: SYSTEM skip, A 0, T 0, X and D as loaded (two string addresses);
  ZZNOUSER, LANE2 and GUEST 047B, RT 073B, at P+1. Where the user index comes back (A or X) could not be told
  apart: no user with an index other than 0 answered. No form added.
- 152B GetRTName: A 0 gave A 0 D 0; A the own RT description gave A as loaded, D 0; A a list address gave
  T 0, A 001004B, D 136061B whatever the list held. No name was seen in any register; no form added.

## M102 - CREATE-FRIEND, DELETE-FRIEND, SET-FRIEND-ACCESS, LIST-FRIENDS, SET-INITIAL-FRIEND-ACCESS: built as measured; the cases below are open (open, 2026-12-09)

Built at the @ prompt (`mon_command_line.c`, test `command_line` `friends`) from lane 2, nd-lang
`docs/measurements/friends-2026-12-09.md`: the questions, the refusals (047B/046B no such user, 045B ambiguous,
063B, 064B, 065B, 066B, 021B, 025B, 044B), the slot numbers with free slots kept, the LIST-FRIENDS text to the
terminal and to a file, the access letters, and the effect on another user's open. These stop by name, as none was
measured:

- a friend name of 14 to 16 characters (13 was taken as a name, 17 gave TOO LONG PARAMETER), an empty name answered
  to FRIEND NAME: in CREATE-, DELETE- and SET-FRIEND-ACCESS, a name with a character other than A-Z, 0-9 and -, a
  name with a directory before it;
- access letters with N other than N and NR (NR gave NONE; 237B's reading gave own READ for NR, so the two readers
  differ and RN, NW are not guessed);
- the five commands inside a MODE job with a parameter missing;
- SET-FRIEND-ACCESS with both a bad name and bad letters: SFRIA reads the letters before the lookup (147327B before
  147344B), so the letters are checked first; the order was read, not measured.

The initial friend access does not last past a new start on lane 2: SET-INITIAL-FRIEND-ACCESS RWACD, LOGOUT, the
machine stopped, the same pack booted again, and the next CREATE-FRIEND gave READ (nd-lang
`docs/measurements/per-user-settings-2026-12-09.md`; where in memory CRFRI reads it, 147070B LDA I 60, is not
carved). ndmonlib wrote it to USERS.JSON `ndfs.initial_friend_access` and so kept it past a restart of sintranx
(RWACD after the restart). Now it is kept in the system record (`MonSystem.initial_friend_access`), READ at each
start, and USERS.JSON is not written. The manual's RWA default and
its "default = no change" for an empty answer are not what SINTRAN III did (an empty answer gave NONE).

## M101 - SET-TERMINAL-TYPE through the shell helper `mon_shell_set_terminal_type` does not read the line as SINTRAN III (closed, 2026-12-09)

SINTRAN III (lane 2, nd-lang `docs/measurements/set-terminal-type-forms-2026-12-09.md`; CSTTY 075302B with AGPAR
and GPAR): `SET-TERMINAL-TYPE,,103` and `SET-TERMINAL-TYPE ,103` set the own terminal to 103,
`SET-TERMINAL-TYPE ,,103` sets 0, `SET-TERMINAL-TYPE,103` and `SET-TERMINAL-TYPE 103` take 103 as the terminal number
and print ILLEGAL PARAMETER. The @ prompt's command layer (`mon_command_line.c`, test `command_line`) does all of
these. The helper `mon_shell_set_terminal_type` (`mon_terminal_types.c`), which nd100x and nd500x call only when
their shell runs without ndmonlib's commands, takes the last word it is given as the type when it starts with a
digit. nd100x gives it the line cut at spaces (`parse_tokens`, `nd100x_shell.c`; nd500x's cut not read), so there: `SET-TERMINAL-TYPE 103` sets 103, and `SET-TERMINAL-TYPE ,103` or `,,103` lists the
VTM types instead. The words it is given have lost whether a space or a comma followed the command name, so it
cannot read the line as GPAR does; the fix is to hand it the whole line.

Closed (nd100x 00b7149): nd100x's shell hands SET-TERMINAL-TYPE and GET-TERMINAL-TYPE the whole line as typed and
runs it through `mon_command_begin`, the @ prompt's reading; the shell's own name ends at a space or a comma. Tests
nd100x `shell_tests` (the comma form was an unknown command before) and `ndmon_shell_tests` (16B after
`SET-TERMINAL-TYPE,,103` gives 103). nd500x's shell has no such path: every line goes to `mon_command_begin`
(`run_command_line`, `nd500x_shell.c`); its test `shell_commands` types `SET-TERMINAL-TYPE,,53`. The helper
`mon_shell_set_terminal_type` has no caller in nd100x or nd500x now; it is left in place.

## M96 - Stop on a full page (52B bit 2, TERMINAL-MODE's third answer): built; the cases below are open (open, 2026-12-09)

Built as a port of the terminal driver's SCREEN word (13-MRES-SINI.NPL 110065B..110105B input,
111107B..111157B output; MP-P2-TERM-DRIV.NPL W1100 the same): `mon_terminal_page_before/_after/_input`
in `src/support/mon_terminal_state.c`. After 20 line feeds since the last typed byte one BEL goes out
and the output waits; a typed byte goes on, a NUL is thrown away. TERMINAL-MODE takes YES and NO for
the third answer; a log-in sets the four modes to NO (ND-60.128.5 page 299, rule 2). Lane 2: nd-lang
`docs/measurements/page-stop-lane2-2026-12-09.md`. Test: `page_stop`.

Measured again 2026-12-26, new-planc row DOCPS1, lane 2 boot 193 (WSL ~/mlow-keep/b193-session.log): the keys typed
at the stops of LIST-FILES ,,TERMINAL (a W at the first, one space at each of 12 later ones) were not only taken as
"go on": they were kept as input, and the next prompt read "@W            HO-IS-ON" (answered AMBIGUOUS COMMAND).
The session log holds 7 BEL bytes. Whether ndmonlib keeps the byte typed at a stop as input the same way is not
checked against `page_stop` here.

Open:
- **ESCAPE at a stop.** Lane 2 printed 5 more lines (FILE 59..63) and then `@`: the rest of the
  driver's output ring buffer, while LIST-FILES was held because the ring was full. ndmonlib has no
  output ring: a writer waits at the stop itself, so after ESCAPE the output goes on until the
  program or command looks at the break. The ring's size for terminal 1 was not measured.
- **FLAGB 5LCHAR and the escape word's high byte** decide whether a NUL is thrown away (110075B..
  110105B). Not modelled; the NUL is always thrown away, as measured on terminal 1.
- **A console that cannot wait for a new byte** (no `wait_for_new_input`, or bytes already waiting
  and no way to see a new one): SINTRAN III stays stopped; ndmonlib logs a warning and goes on.
- **Form feed**: 111157B `T+24=:SCREEN` with T = SCREEN, ported so; not measured.
- Output to another terminal (`mon_terminal_put_other`), the log-in text (`mon_login.c put`), the RT
  loader's text, TADADM and MODE job output do not pass the counter.

## M100 - MODE ported from S3CP (MODE 102555B, GCOM 035567B, TCI 027032B, NWBPA 042452B, JABOR 015772B): the parts below are open (open, 2026-12-09)

`src/support/mon_mode.c` and the MODE row of `mon_command_line.c` port the job runner of SINTRAN III L07 step by
step from NDInsight `tools/sintran-segment-carver/versions/L-VSX-500/re/command-processor/MODE-BATCH/`: B-103,
RIFIL, ROFIL and the MODE stack (limit 20 words: 11 jobs, the 12th MODE prints MODE STACK OVERFLOW and aborts); in a
job the input is switched before the output parameter is fetched, so OUTPUT FILE: reads the new file; an empty
parameter in a job is the job's current file; GCOM's reading (CRs and spaces passed over across lines, the first
other character must be @, TAB a space) and TCI's (parity bit cleared, capitals, CR LF after a CR); an answer to a
question in a job is a command line (no @: ILLEGAL COMMAND, abort); the abort prints `*** BATCH JOB ABORTED ***` once
and ends every level, closing all their files; the end of a level closes its own files but not those an outer
level uses, and prints nothing. Test `command_line` (`mode_vectors`: Q1 to Q5 of TEST-VECTORS.md, 10 checks failed
on the code before the port). Open, today's behaviour kept:
- **The resident's MON 1 on a job file is not carved**: the echo of each byte as it is in the file (a file gets it
  with its bit 7 as stored; the terminal without bit 7, not measured there), the LF dropped and not echoed, and the
  end of a file: an inner level then ends (NWBPA) and the reading goes on in the outer file, as MP6 showed; the
  outermost file gives MON_MODE_END to the shell.
- **The last CR LF of the outermost job** (MMI) is written by `mon_mode_end`; NWBPA's depth-0 branch 042544B is not
  decoded. The empty line a job begins with is written by `mon_mode_set_output`; which routine writes it is not
  carved (lane 2: MMI, vector Q2).
- **ESCAPE in a job**: not carved; the shells do what they did.
- **AGPAR 035705B** is not walked: a question in a job reads a GCOM line and the @ is left out of the answer
  (inferred from MP3 and MP6, where `@CC P3 END` gave NO SUCH FILE NAME).
- **At the terminal** both questions are asked before the input is switched, as before the port: what the line
  editor EDIT 026060B reads an answer from once RIFIL is switched is not carved.
- **What the error exit B-40 prints**: at the terminal framed (MODE NOSUCH,"OJ"), in a job the text and the abort
  (MMB) - taken from lane 2, the routine is not carved.
- **FILSYS 016561B** with inline word 072465B (what it checks on the files) is not ported; the default types
  M[145376B] and M[145370B] are taken as MODE and SYMB from lane 2.
- **Still stopped by name**: lines from the terminal (`MODE ,X` at the terminal, `MODE TERMINAL`); an input open
  that answers an error other than NO SUCH FILE NAME and NOT READ ACCESS; an output that the output-file reader
  does not take (the MODE is taken back, `mon_mode_undo`, which is not SINTRAN III); a line longer than 511
  characters (the size of GCOM's buffer 144744B is not carved); a job that ends before a question's answer.
- A job file is read whole when its level opens it (it stays open as RIFIL); a write to that file while the job
  runs is not seen.
- Whether a program reading file 1 gets the bare CR of a `\r\r\n` line end: today's (it does).
- BATCH (B-103 = 1 and -1) is not in this port; its carve is incomplete.

## M99 - The @ prompt's parsing ported from S3CP: the parts below are open (open, 2026-12-09)

`src/support/mon_s3cp.c` ports SINTRAN III L07's command processor parsing routine by routine (NDInsight
`tools/sintran-segment-carver/versions/L-VSX-500/re/command-processor/S3CP-PARSER/`): TCI/ETCI's capitals,
SINCO's word (leading spaces and a first non-word character run the empty-name record 255: nothing), ABL1/COMAB,
the five GPAR entries (I, S, N; errors 337B, 174B, which entry prints and which ends the caller), CLPAR (the text
reading, the missing parameter at the terminal and in a job, the S?, I?, A?, X and P? types, errors 21B, 23B, 24B,
44B) and the 3COMT kind of each command (word 1 = 177777B: the S3FS commands, read by CLPAR). `mon_command_begin`
and `mon_command_answer` use it for the word, the lookup, the capitals and the parameters of every S3FS row with
question texts; `mon_command_program` reads the name with GPAR S and prints `"NAME"` and the OPEN's text for every
OPEN error (070467B). CREATE-FILE's page count is CLPAR's I? with decimal the default. Tests `s3cp` (the routines)
and `s3cp_vectors` (the typed lines of TEST-VECTORS.md; 13 failed on the code before the port). V10 (LIST-FILES and 85 A: TOO LONG PARAMETER) comes from LIST-FILES' first CLPAR call: descriptor SS at 043474B, T = 074B (155514B-155521B).

Open (kept as before the port, each named):
- **Which descriptor and T each S3FS command passes to CLPAR**, and which GPAR entry each S3CP body calls
  (S3CP-PARSER README "Not read yet"). Until then the S3FS rows read their parameters with CLPAR's text rules and
  check them in their bodies (`check_name` and the rest); the kind-0 rows (HELP, MODE, SET-TERMINAL-TYPE, HOLD,
  RT-LOADER...) keep `cut()`, `last_empty_asks` and `name_comma_empty`; the MON-type rows (RT, RTON, RTOFF) keep
  them too, as SGPAR's descriptors at 060227B and GPAR R (037720B) are not read.
- **TAKE-USER-SPACE** has no question texts in its row, so the number of parameters its body reads is not known
  to CLPAR: it keeps `cut()`.
- **The one comma after the command word** of an S3FS command (CREATE-FILE,CFC:DATA,0 made CFC:DATA on lane 2):
  CLPAR alone would read an empty first parameter; the code that takes the comma is not read. Kept.
- **A missing parameter in a MODE job**: CLPAR gives an empty parameter (046026B), so an empty page count would
  be 0; lane 2 printed NOT DECIMAL NUMBER for CREATE-FILE PQ1:DATA in a MODE file (MP1). The two do not agree;
  the JOB_* column of the rows is kept.
- **A first `(`** (051620B calls 070130B, not read): the line goes to the program file as before.
- **The reentrant subsystem table** (044002B): the look-up is ported (`reentrant_lookup` in mon_command.c; lane 2,
  nd-lang docs/measurements/reentrant-subsystem-start-2026-12-09.md): ABLOO's name rule, 343B AMBIGUOUS SUBSYSTEM
  with no file opened, the file path for no match and for a name starting with `(`. A found subsystem gives
  MON_COMMAND_START_REENTRANT (mon_command_reentrant_found), for every user (lane 2: a subsystem
  DUMP-PROGRAM-REENTRANT made started for RONNY, section 5 there); the host enters its pages with
  mon_nd100_reentrant_enter (every segment page as 323B enters an area page; RSEGM's low byte := the segment, its
  high byte kept, as MON 167 REENT ends in the VSX J source, 12-EX-MRES-SINA.NPL OUT:). Carved as far as
  MON 167 (NDInsight re/command-processor/REENTRANT-START). DUMP-PROGRAM-REENTRANT takes START and RESTART from the
  :PROG header's words 0 and 1 (lane 2: REGSUB from PREGSA 0B 0B, the products 0B 1B). The registers at a start:
  what the program before had at its MON 0 (MonRtRegisterBlock.left, mon_nd100_start_registers). Open:
  - The registers after a log-in or a command such as DUMP-PROGRAM-REENTRANT: lane 2 gave the command
    processor's values (000042 000001 000000 026125 027034 144200 after RONNY's log-in; 001130 000001 000001
    000000 001133 000560 after the dump); mon_nd100_start_registers gives none after a log-in (the hosts' 0) and
    what the last MON 0 left after a command. Neither is what SINTRAN gives. A program that ended otherwise than
    by MON 0 leaves the block as it was (not measured).
    Measured 2026-12-14 (nd-lang probes REGSA, as PREGSA, and REGSW, which sets the same registers as REGSA and
    then loops with no monitor call; lane 2 as SYSTEM, logged in again between runs): after a log-in, twice
    000042 000001 000000 026125 027034 144200 (X T A D L B); after a program that ESCAPE stopped in its loop,
    that program's registers (000011 000022 000044 000033 000064 000055), as after a MON 0; after a program that
    ended with an error (BACKGAMMON's BASIC RUN ERROR, TELNET-CLIEN-D01's NO ROUTINEERROR HANDLER),
    000040 000001 000000 026125 027043 144200, both times. L 027034 and 027043 and D 026125 lie in S3CP's TCI (027032, S3IMED; NDInsight
    re/command-processor/S3CP-PARSER/TCI-ETCI.md): L is the return of the JPL at 027033 or 027042, T 1 is the
    SAT 1 before TCI's MON 1 at 027063, B 144200 the S3CP frame. So after a log-in or an error end the block
    holds the background program's registers at TCI's terminal read; why a MON 0 or an ESCAPE end does not
    get them written over by the same read is not carved. sintranx gives 0 in all three of those cases.
    A second log-in set, which the TCI reading above does not explain (nd-lang docs/measurements/
    lane-c-round10-2026-12-14.md, lane 2 as LANE2, PREGSA the first program after the log-in, with LIST-BATCH-PROCESS,
    WHO-IS-ON or LIST-FILES ,, typed before it): 000024 000001 000000 000124 001027 000201 (X T A D L B), the same
    after each of the three commands. And the first PREGSA after BRF-LINKER-C01 in lane2-nd100.sh's own run got
    027514 000001 000000 003777 027515 002602 (reentrant-subsystem-start-2026-12-09.md section 5). So the values
    differ by user or log-in path, and no one set may be written in (checked again 2026-12-25, MON lane low; the S3CP
    start path is being carved by MON lane high, and only what that carve explains is to be built).
    Not built: a constant would copy the answer, not the mechanism.
    Programs this is known to change: GRAFS started by LOAD-BINARY as BPUN-FILES on the base pack (instruction
    lane, new-planc docs/measurements/nd100-instruction-diffs-2026-12-23.md section 31, lane 2 with the guest MON
    trace): its first MON call (167B at P 167222B) had D 000124 L 001027 B 000201 on lane 2, the set above, and
    0 on sintranx m10; after it GRAFS prints "- STACK OVERFLOW - L=" with L 055702B on lane 2 and 057327B on
    m10. NOT VALIDATED: that GRAFS was the first program after the log-in in that lane-2 row.
    Carved 2026-12-14 (L07 resident common code and S3CP; nd-lang docs/measurements/test-system-layout-2026-12-13.md,
    lane C rounds 2 and 3): the program start (014220) writes only word 0 (P) and bit 0 of word 6 of the block
    at 144330 (P X T A D L S B); ESCOP 002170 and XEROP 002165 store the level-1 registers there (SRB 10 at 002175);
    S3CP 042300 and resident 017057 copy the background record's saved registers (144450 + 7) there. Built: the
    ESCAPE case, mon_nd100_escape_registers (the stopped program's registers, from the CPU). Still open: after a
    log-in and an error end the block holds S3CP's own registers at TCI, which sintranx does not run; who runs
    042300 / 017057, and when, is not read.
    Names, read 2026-12-14 in the L07 symbol lists (NDInsight SINTRAN/NPL-SOURCE/SYMBOLS/L07) and the L carve
    (tools/sintran-segment-carver/versions/L-VSX-500/segments): 144330 is ESCBL (SYMBOL-1-LIST, N500-SYMBOLS),
    042300 is ESCQE (SYMBOL-1-LIST), 017045 is MENTR (SYMBOL-1-LIST). Word 032123 holds 017045 in both
    025-S3IRPIT and 016-S3SRPIT (load address 032000; words 032114-032133 there: 004204 145460 144340 026334
    032000 144450 144517 017045 032201 004205 012210 032655 174200 153613 146157 173407). Lane C round 4 read
    that word as the pointer to MENTR of the block at 144330; that the block belongs to MENTR is its reading
    and is not checked here (no word 144330 is in those 16).
    Measured 2026-12-14 (nd-lang docs/measurements/lane-c-round6-2026-12-14.md, lane C round 6, lane 2 with
    the DAP debugger and the guest MON trace): at 014124B, the word after the start's MON 3B, the block at
    144330B (read through the alternative page table) was P 000100 X 000024 T 000001 A 000000 D 000124
    L 001027 S 000044 B 000201, and TAILT's first instruction had exactly those X T A D L B, so a program
    starts with words 1-7 of the block. During the log-in neither ESCQE 042300B nor MENTR 017045B ran.
    A log-out and a log-in leave the block as it is (LANE2 and SYSTEM: TAILT after PTMT, LOGOUT and a new
    log-in started with X 002000, the X of the last MON 0); built: the log-in no longer clears it. After a
    boot the block holds what the pack holds: the eight words are on the base pack ND5000.IMG (2048-byte
    page 2942, word 0330B), so the "first program after a log-in" values are the last program's that ran
    on that terminal before the pack was saved. Writers seen with a write watch on the block: ESCOP's
    SRB 10 at 002175B at a MON 0 (the program's registers, X written over at 002177B with the program's
    X), and a copy of the background record's words 144450B+7 (X := B+7, LRB, SRB into 144330B) at 027100B
    in the segment of PCR 021606B, the same steps as MENTR and ESCQE. The REGSA values "after a log-in"
    above were not right after a log-in: that run assembled and linked REGSA (MAC, BRF-LINKER) first.
    Open: which ends run the 027100B copy; a second terminal (not measured: terminal 39 answered SYSTEM
    UNAVAILABLE); sintranx has no pack page, so its block starts at 0 and COS-FAU-VSX-E03 still reports
    027765B, not lane 2's 027111B.
    Measured again 2026-12-14 (nd-lang docs/measurements/lane-c-round12-2026-12-14.md, lane C round 12, lane 2,
    probe PREGSA printing the X T A D L B it starts with): the round-6 reading is right. In the same session,
    PTMT, TAILT, PREGSA, LOGOUT, ESCAPE, log-in (name and empty password in one send), PREGSA: the second PREGSA
    started with the first one's end registers (X 11 T 22 A 44 D 33 L 64 B 55); with TAILT last before the
    LOGOUT it started with TAILT's (X 002000 T 1 A 60 D 124 L 1027 B 201); the same as SYSTEM. Round 11's
    X 42 T 1 A 0 D 26125 L 27034 B 144200 come from a SECOND ESCAPE typed at the ENTER prompt after the
    log-out: one ESCAPE keeps the block, two ESCAPEs give exactly those six values (runs L2 and L4). So it is
    the ESCAPE writer (ESCOP, SRB 10 at 002175B: the level-1 registers) storing the command processor's own
    registers while it waits for the user name; L 027034 is the word after `JPL I ,B -37` at 027033B in the
    carved 013-S3SCP (load address 026000B), whose path goes on to MON 1 at 027063B. That the command
    processor runs from 013-S3SCP at that moment is read from the carved bytes only, not from a live page
    table. sintranx does not run the command processor, so it has no such registers to store: the values can
    only be copied, and are not built. The 027100B copy (X := B+7, LRB, LDX, SRB 40 at 027102B-027106B) is in
    the carved 006-S3FS and 012-S3SFS (both load address 026000B, same words); which ends run it is still open.
  - An ESCAPE typed at the @ prompt after a MON 0 end (open, 2026-12-23). Measured from lane B's run
    qfmacstart3 (CC-COM-100, ESCAPE; F32-FMAC-1920C, )9EXIT, its MON 0B at P 170266B with X 2 T 170265 A 0 D 1
    L 170265 B 160473; ESCAPE at @; FMAC-1920C): FMAC-1920C started with X 000040 T 000001 A 000000 D 026125
    L 027043 B 144200, the same six as after an error end above. So on lane 2 the ESCAPE at @ writes the
    command processor's registers over the MON 0 ones; sintranx keeps the MON 0 ones (X 2 T 170265 ...).
    Whether FMAC-1920C behaves differently because of it is not measured. Where each value comes from (carved
    TCI 027032B in S3IMED, NDInsight re/command-processor/S3CP-PARSER/TCI-ETCI.md and MODE-BATCH/TCI-027032.md):
    T 1 is the SAT 1 before TCI's MON 1 at 027062B; D 026125 is the return address `COPY SL DD` keeps at
    027032B, the word after EDIT's call of ETCI/TCI in its loop at 026124B (EDIT.md); B 144200 is the S3CP
    frame; X is word 42 of the record [B-146] loaded at 027035B; L 027043 is the return of `JPL I 56` at 027042B
    into resident 004273B (RRPOO/ESCON), made when bit 1 of that word is set and CUSER (146274B) is not
    negative; L 027034 (the two-ESCAPEs-at-ENTER case) is the return of 3ENTE at 027033B when it is not made.
    A is loaded at 027040B from CUSER and nothing after it on the terminal path loads A before MON 1.
    ESCON 004273B (resident common code, read in NDInsight's resident SINTRAN-DATA_commoncode.dis): it stores
    T A D at 004267B (STF at 004274B), and on its long path B, X, L at 004264B-004266B (004305B-004310B); its
    exit 004443B-004452B loads them back (LDX, L, B, LDF) and returns by EXIT. So on that exit A is CUSER and
    X is word 42 as TCI read them. Open, NOT VALIDATED, three points: (1) A 0 would then be CUSER 0 also when
    RONNY was logged in (the REGSA run above), which is not checked; (2) X 000040 has bit 1 clear, yet L 027043
    says the call was made - the two do not fit unless ESCON's other path, 004343B-004346B (IRW 20 into the
    level-1 B X A P registers, SAA 4, MST PID, ION, then JPL I 120 with no return), is where the ESCAPE is
    taken, which is not read; (3) where word 42 of the [B-146] record gets 40B (and 42B in the ENTER case) is
    not carved: no writer was found in the carve notes. Measured 2026-12-23 (MON lane high, lane 2 with
    ND100X_GUEST_MON_TRACE=1: SET-TERMINAL-TYPE ,93, ND-500-MON-J, HELP, EXIT, ESC at its ND-5000: prompt):
    ETCI's X at its MON 1 at 027153B was 000042 at every read before the ESC and 000040 at every read after
    it, so the ESC clears bit 1 of that word; which instruction clears it is not carved. Not built: copying the six values would copy S3CP's
    answer (nd-lang question 48).
  - The parameter list at 144047B that 014164B gives MON 167 is S3CP data set at run time (0 in the carved
    image): not read.
  - 323B SegmentOverlay from a program started as a subsystem (lane 2, nd-lang probes MONST and MONSU,
    docs/measurements/reentrant-subsystem-start-2026-12-09.md section 6): built for the subsystem's own segment
    (the products' call): area pages get the segment's pages and lose a copy the program wrote (WREENT); a page
    outside the areas the program has its own copy of keeps it; the same segment again over the same areas keeps
    the copies (also for a file). For a program from a file, an area page past the segment's pages stays the
    program's page (MONST as a file). Five-page probes MONSV, MONSW and MONSX (section 7 there, as a subsystem and
    as a file): a page that goes back to the program with no swap copy ever written read words no one in the run
    wrote (the same word per page across programs, where from not measured); such a page's entry is now "not in memory",
    so the program stops on a page fault if it touches it. That is a segment page outside the first call's areas
    the program has not written (FILE-RESTORE-A page 51B, BATCH-PG page 11B), an area page past the segment's
    pages, and the pages a later call takes off (see M45). A first 323B with another segment than the subsystem's
    own: built 2026-12-11 from probe MONSZ (nd-lang docs/measurements/reentrant-subsystem-other-segment-2026-12-11.md section 1): the area pages get the call's segment, the pages of
    the subsystem's own segment outside the areas go as with its own segment.
  - The class word 045503B of a subsystem not made by DUMP-PROGRAM-REENTRANT (BACKUP-SYSTEM-I on the pack), and
    070002B (record word 1 177777B, the ND-500 standard domains): ndmonlib's table has neither.
- **3COMT class bit 15** (COMAB skips such records) is not read; the host's list holds each name once.
- **Lower case**: the terminal bits that keep lower case (word 3 bit 5, word -22 bit 7) are not modelled; every
  line, parameter and answer is put in capitals. Passwords typed as answers to CHANGE-PASSWORD are not.
- **The Row column `clpar`** is not read any more (the reader follows 3COMT word 1); it goes when the rows table is
  next edited (other work had that table open).
- **70B from a program** (`mon_command_line_nd100`) and the MODE reader's `@` (GCOM job path 035575B) are not
  switched to the port.
- **The line editor** (EDIT 026060B: vectors V2, V3, V7, V8, V40-V44) is the host's, not ndmonlib's.
- **The first program after a start gets 0 registers, where lane 2 gives the pack's leftovers** (2026-12-23). The
  block a program starts with (ESCBL, 144330B) is written by the program before it at MON 0 and at an ESCAPE (built:
  mon_work_0B_ExitFromProgram, mon_nd100_escape_registers, read back by mon_nd100_start_registers). After a boot
  SINTRAN III has what the pack holds there: on the lane-2 base pack ND5000.IMG, page 2942 word 330B,
  105151 000024 000001 000000 000124 001027 000044 000201 (P X T A D L S B), read with Python on 2026-12-23. These are
  exactly the registers XCL001FD started with at 000011B on lane 2 (MON lane low, lane 2 with the debugger). ndmonlib
  has no pack, so its first program gets the host's 0. Left so on purpose until Ronny answers question 47 on nd-lang's
  test-system-layout page: (a) leave it at 0, (b) read the block from a pack image.
  NOT VALIDATED: that the IRW 20 at 014137B is what puts the block's words into level 1's registers before the
  program's first instruction (no write watch was run on level 1's register block).
GRAFS reads its start L (return address) and B (frame for the jump at 167246); read 2026-12-25, page new-planc docs/measurements/grafs-start-registers-2026-12-25.md. Runs wait for D14.

## M98 - OPERATOR, SET-AVAILABLE, SET-UNAVAILABLE, RTON, RTOFF (136B/137B), ABORT of a passive program, SCHEDULE: built as measured; SET-PERIPHERAL-FILE, SINTRAN-SERVICE-PROGRAM open (open, 2026-12-09)

**2026-12-13, round 22:** OPERATOR through 70B from an ND-100 program is built (nd-lang probe MPAF,
`docs/measurements/round22-lane2-2026-12-13.md` section 1: the same lines, one CR LF after the text instead of
two; test `command_files`). Open: OPERATOR with no text through 70B, and the cases below.

Measured by SYSTEM on terminal 1 of lane 2 (nd-lang `docs/measurements/operator-available-schedule-2026-12-09.md`)
and built in `mon_command_line.c`, `mon_login.c` (the refusal) and the 136B/137B handlers, with tests
`command_line` (`operator_available`, `rt_on_off`) and `sessions` (the refusal in `log_in`). Open, each stops by name:

- OPERATOR on another terminal than 1, with an error device other than 1, without a text inside a MODE job.
- SET-UNAVAILABLE with a text that does not end in `$` or has small letters (what a log-in then prints is not
  measured: lane 2 has only terminal 1 here), and without a text inside a MODE job. ndmonlib starts available;
  a booted lane-2 pack starts unavailable (UNAFL 1) until SET-AVAILABLE. A TAD refused so is disconnected by
  CONNECT-TO on lane 2 (`tad-login-lane2-2026-12-07.md`); the TAD driver here does not end the link: not built.
- RTON/RTOFF with an octal address, RTOFF alone; 136B/137B from a program (not measured; built from the manual
  for an address that is an RT description), with RTProgram 0 or an unknown address; RT of a program after RTOFF.
- SCHEDULE: built (`run_schedule`, test `command_line` `schedule`, 12 checks failed first). The earlier note
  that 503B is no device 122B reserves was wrong: 503B = 323 is reserved in the input part (MC28 list), and the
  numbers SCHEDULE took (77, 503, 1205) and refused (5, 767: DEVICE NUMBER OUT OF RANGE) match that list. Run OPA3:
  LIST-DEVICE 1205,0 said NOT RESERVED after SCHEDULE 1205, so nothing is kept reserved; 503,5 gives DEVICES MUST
  BE SCHEDULED IN ASCENDING ORDER. Open, stop by name: a number that is not octal (9999 gave ANOTHER DEVICE
  ALREADY RESERVED once, not understood), a device 122B was not measured on, a device another user holds (SINTRAN
  III waits), what an earlier reservation of the user's own does (SCEDU 105065B-105112B not read through).
- SET-PERIPHERAL-FILE: measured (a quoted new name makes a file of kind PERIPHERAL with the device number,
  printing nothing; FILE ALREADY EXISTS; NO SUCH FILE NAME; DEVICE NUMBER (OCT): ; run OPA3: LIST-FILES shows
  `FILE 92 : (PACK-ONE:SYSTEM)PFX1:;1` with an empty type; OPEN-FILE of one for 1731B gave FILE NUMBER IS 001731
  and LIST-OPEN-FILES listed it as 101B; for device 5 NO SUCH LOGICAL UNIT), not built: the file layer has no
  peripheral file kind (the .xat keys exist: `ndfs.file_type_flags` bit 1, `ndfs.device_number`, as ndtool
  writes them), ndmonlib has no FILE-STATISTICS, and which device numbers exist for an open is not known.
- SINTRAN-SERVICE-PROGRAM: an empty line and the prompt `*` measured; SEGMENT-WRITE-PROTECT not measured.

## M97 - HOLD, LIST-OPEN-FILES, CONNECT-FILE, CLOSE-FILE, LIST-BATCH-PROCESS, ABORT-BATCH, DELETE-REENTRANT at the @ prompt: built as measured; the cases below are open (open, 2026-12-09)

**2026-12-13, round 22:** HOLD through 70B from an ND-100 program is built: nothing printed, the program waits
in the 70B call (mon_command_line_nd100, MonSession.command_hold_on; nd-lang probe MPAF cases 2 and 3; tests
`command_files`, `mon_handlers`). Open, stop by name: a count of 0, an octal or negative count, other than two
parameters, unit 0 or above 4, and an ESCAPE during the wait - none measured from a program; how long the wait
lasts was not timed on lane 2 (the body's 104B, as at the @ prompt).

Measured by SYSTEM on terminal 1 of lane 2 (nd-lang `docs/measurements/commands-hold-files-batch-2026-12-09.md`)
and built in `mon_command_line.c` with test `command_line` (`hold_files_batch`, 46 checks failed on the code
before). Open, each stops by name:

- HOLD: the wait is built (MON_COMMAND_WAIT, the host waits and an ESCAPE ends it; mon_command_wait_end; nd-lang
  `docs/measurements/hold-2026-12-09.md`, where HOLD 1,3 waited a minute). Open, each a stop by name: unit 0 or
  above 4 with a count above 0 (ERROR 12 ILLEGAL TIME PARAMETER and an error-device report, not modelled); a
  negative count and a count above 32767 (they waited until ESCAPE; how long is not known); an octal count other
  than 1B; ESCAPE in a MODE job inside another, and in a batch job.
- ESCAPE at the @ prompt closed every file CONNECT-FILE opened (LIST-OPEN-FILES empty after it): ndmonlib
  has no ESCAPE-at-prompt entry for the host to call; not built.
- CONNECT-FILE: numbers outside 100B-177B other than 1 and empty, a name with no type, other pairs of the own
  terminal's opens; CLOSE-FILE -1 with the scratch file open, a second parameter, numbers outside 100B-177B.
- LIST-OPEN-FILES to a file; the version is printed ;1 as LIST-FILES does.
- ABORT-BATCH 0 and 6 to 8 and above 9; a process with a job running (ndmonlib's batch processes have no jobs).
- DELETE-REENTRANT of a name in the list (lane 2 printed NO SCRATCH FILE OPENED WITH FILE NO. 100 and SEGMENT
  NUMBER 130B IS NOT CLEARED for BACKUP-SYSTEM-I, and for an ND-500 standard domain the text USE THE
  ND-500-MONITOR COMMAND DELETE-STANDARD-DOMAIN; ndmonlib's list has no standard domains).
- DEFINE-REENTRANT-PROGRAM and LOOK-AT: not measured, not built.

## M95 - ND-100 forms of 56B, 57B and 220B: built; the cases below are open (open, 2026-12-09)

The sintranx console sweep (nd-lang `docs/measurements/sintranx-user-sweep-2026-12-09.md`) stopped 97
ND-100 programs at 23 calls with no ND-100 calling form. 57B and 220B, and 56B, which sets what 57B
reads, now have one (so has 317B: A the text, as 70B, measured, nothing open):

- **56B SetUserParam, 57B GetUserParam**: A the list, entry 0 the five words; P+1, A 0 (nd-lang probes
  MONUP, MONUQ on lane 2). The words are kept in `MonSession.user_param`, zero after log-in. A
  log-out sets them to zero (built 2026-12-11: as LANE2, 1 2 3 4 5 set by 56B, after LOGOUT and a
  new log-in 57B gave five zeros; nd-lang `docs/measurements/moncall-56b-57b-logout-2026-12-11.md`). Open: the words SINTRAN III writes after `@ENABLE-TERMINATION-HANDLING` (not modelled); both
  calls from an ND-500 program (stop by name).
- **220B DirectOpen**: the register form of 50B, measured from an ND-100 program (nd-lang probe MONDA,
  2026-12-10). SYSTEM and RT on another user's file are built: the file's own tier decides, measured as
  SYSTEM, as user RT and as an RT program (nd-lang `docs/measurements/moncall-220b-other-user-2026-12-10.md`).
  X = 0 (the name from the terminal) built 2026-12-11: read as 50B reads it, no prompt, echoed up to
  RETURN as a bare CR (nd-lang probe MONUC on lane 2: MONUC:MAC opened, skip, 101B; NOSUCHFILEX 056B at
  P+1; `docs/measurements/moncall-220b-2b-devices-nd100-2026-12-11.md`). Measured with nd-lang probe MONDB
  (`docs/measurements/moncall-220b-access-rt-2026-12-10.md`) and built: an RT program gets the own
  tier with 220B and opens as user RT with 50B (MonSession.rt_program; who gave the RT command is
  MonRtProgram.started_by); access codes 3, 4, 6, 7, 10B and 11B with the own tier
  (mon_rights_open_error). The owner on its own files (nd-lang probe MONDA run as LANE2, command file DOP2,
  lane 2, 2026-12-22): 220B answered exactly as 50B in all twelve cases (test_mon_handlers, passed with the code
  as it was). Still stopped by name: 220B from an RT program another user than SYSTEM or
  RT started (the RT command gave LANE2 PROTECTED COMMAND, so none was seen); codes 6 and 7 with C
  but not all of R, W, A; code 10B on an indexed file whose tier has neither R, W, A, C nor R, W
  without C, or on a file whose kind the side file does not say; codes 12B and 13B with a tier
  other than R, W, A and C.

The other 20 calls of the sweep still have no ND-100 form and stop in `mon_nd100_no_form`: 60B, 254B,
347B, 327B, 152B, 250B, 274B, 134B, 140B, 237B, 315B, 217B, 205B, 331B, 325B, 54B, 342B, 334B, 67B,
212B.

## M94 - The commands DISABLE- and ENABLE-ESCAPE-FUNCTION: ported from S3CP, the rest stops by name (open, 2026-12-10)

Ported from the S3CP routine CDESC/CEESC (075671B, L07 carve) and measured on lane 2 (nd-lang
`docs/measurements/escape-function-2026-12-10.md`; earlier `create-user-entry-and-escape-function-2026-12-09.md`
sections 3 and 5). Built, at the @ prompt and from an ND-100 program (70B and 317B, `NAME,` and a number up to the
next comma; IN-CONV-XX-A03 and IN-LINK-XX-B01 pass `DISABLE-ESCAPE-FUNC,,,`): an empty number or the own terminal
sets or clears the own 5IESC; a number that is no terminal prints ILLEGAL PARAMETER (CR LF after it at the prompt,
nothing from a program); no number prints the framed ILLEGAL PARAMETER; another user's terminal by SYSTEM is set in
that session, by any other user refused with YOU ARE NOT AUTHORIZED TO DO THIS at the prompt; a log-out turns ESCAPE
on again (mon_session_logout). Tests `command_line` escape_function and `mon_handlers`. Still open, stops by name:
user RT for another terminal, a terminal of the system nobody uses, a TAD terminal (the driver's 7CESC for this
command not measured), another terminal from a program by another user than SYSTEM, `NAME` alone and `NAME 1` from
a program, a MODE job.

## M93 - 70B from an ND-100 program with a text that begins with spaces: built as measured (fixed, 2026-12-09)

Probes MONSK, MONSL, MONSN on lane 2 (the same measurement file, section 5): `  SABLE-ESCAPE-FUNCTION,` (the text
the game SKATTEJAKT passes) and `  DISABLE-ESCAPE-FUNCTION,` printed nothing, came back at P+1 with A D T X as
loaded, and ESCAPE still broke the program after them. ndmonlib does the same for a text that begins with a space
(test `mon_handlers`, 2 checks failed first). Not measured: one leading space instead of two.

## M92 - The terminal driver's count break and DFLAG 5ALEC: built; 511B DVIO's BRKMAX open (2026-12-09)

Read in SINTRAN III's NPL source (NDInsight SINTRAN/NPL-SOURCE and NPL-SOURCE-2), not measured
on lane 2:
- TBREAK (XC-P2-1.NPL lines 73-86, 026151B..026232B) counts each character that has a break table
  and is not refused in NCBRK, sets it to 0 at every break, and breaks a character that does not
  break by the table when BRKMAX is not 0 and NCBRK has reached it (the count break). The driver
  then turns its echo off as at any break (13-MRES-SINI.NPL lines 89-95).
- At a break the driver sets DFLAG 5ALEC when the buffer is full after the byte is put (FYLLE =
  HENTE), else clears it; TTGET clears it when a read finds the buffer empty (line 247), and while
  it is set gives no echo test to a byte the driver did not test (lines 260-264).
- 503B DVINST sets BRKMAX from its byte count MAXBYT, 511B DVIO from its own word 11MXBRK
  (MP-P2-N500.NPL lines 1887-1891).

Built: NCBRK and BRKMAX in the terminal words (MonTermFlags), the count break in
mon_terminal_char_step, BRKMAX from 503B's byte count, and 5ALEC as the session's tin_all_echoed
(mon_terminal_input.c). Tests count_break and all_echoed in test_sessions (7 checks failed first).

Open:
- 511B DVIO does not set BRKMAX: which of its arguments is 11MXBRK is not known, so it leaves the
  value the terminal had.
- 5ALEC needs a full buffer; ndmonlib's buffer holds MON_TERM_INPUT_MAX bytes and SINTRAN III's
  own size is not measured (M7), so the point where it is set is not SINTRAN's.
- The NCBRK use in RP-P2-MONCALLS.NPL lines 2961-2963 (BHOLD+NCBRK against BRKMAX) is not read.

## M91 - COSMOS file access as a client: LIST-FILES and COPY-FILE with a remote name built; FILE-STATISTICS and the rest stop by name (open, 2026-12-09)

`LIST-FILES D100(SYS).` in sintranx printed `LIST-FILES with a character other than A-Z, 0-9, ...`:
the command layer took every name as local. Now a name that starts with a system name (A-Z, 0-9, -
then `(` or `.`) goes to the hook of the COSMOS file-access client (`src/cosmos/mon_fa_client.h`,
`mon_command_set_remote_files`). The client is libxmsg's cosmos::client, attached to the libxmsg
node of the link to that system; the host gives the node and runs the links while the command waits
(`MonFaClientHost`, installed with `mon_fa_client_set_host`). With no host installed a remote name
stops by name.

Built and tested (`test/unit/test_fa_client.c`, against libxmsg `extras/tests/vectors/
fa_list_d100_d102.h`, the D100-lists-D102 capture of RetroIO `DOC/captures/FA-READ-WRITE-2026-08-04`):

- The name forms: `SYS(USER).`, `SYS(USER).NAME:TYPE`, `SYS(USER)."NAME:TYPE"` (xmsg-decode skill;
  the listing capture carries the user as typed, `SYS`), `SYS.(USER)NAME:TYPE` and
  `SYS."(USER)NAME:TYPE"` (both taken by a private D100 copy, nd-lang
  `docs/measurements/d100-copy-cosmos-fa-2026-12-09.md` steps 2a, 2b).
- LIST-FILES: the letter, the reserve, its acknowledgement and the first walk request equal the
  capture (past the apostrophe the real client left an earlier name's bytes, `SYS'EM'`, and a
  left-over pad byte; ours are zeros, as libxmsg's own replay allows); all 49 files printed as
  `FILE n : SYS.(DIRECTORY:USER)NAME:TYPE;VERSION` CR LF. The line form is real SINTRAN's
  (`FILE 0 : D100.(PACK-ONE:SYSTEM)SINTRAN:DATA;1`, RetroIO `FaDirectoryListingTests.cs` 59 and 224);
  the FILE number is the walk reply's slot (libxmsg `fa_replies.h`).

Not measured, so each stops by name (MON_COMMAND_NOT_SUPPORTED with the reason):

1. COPY-FILE with a remote source or destination is built (2026-12-09): the remote side through
   `fa_client_read` / `fa_client_write` (create for a quoted remote name, overwrite for a bare one), the
   local side through the file layer (`mon_file_copy_in`, `mon_file_copy_out`, found and made as the local
   COPY-FILE does). Tested: `COPY-FILE "PATCH:OUT",D102(SYSTEM).PATCH-FILE:OUT` against the captured D102
   server (libxmsg `fa_read_d100_d102.h`), the 17905 bytes equal. Not measured, so it stops: both names
   remote, a quoted remote source, an empty file to another system (no capture writes one), a local file
   kept with its parity bit stripped, a refused local name beside a remote one (which text and name SINTRAN
   prints), a refused remote open. Printed after a copy that worked: nothing. MEASURED for a write to
   another system (step 2a); for a read from another system the screen is NOT measured.
2. FILE-STATISTICS: there is no FILE-STATISTICS command in ndmonlib yet, local or remote. The remote
   print form is measured (RetroIO `FaDirectoryListingTests.cs`, `FILE-STAT d100(system).sintran:data`
   from D102, 2026-07-29).
3. A remote user with a password: how SINTRAN asks for it (a prompt, or `USER(PASSWORD)` in the name)
   is not measured; `SYS(USER(PW)).` stops, and the client sends the blank password's word.
4. A system with no ready link. BUILT (2026-12-12) for a name not in the routing table: the host's
   `reach` answers -2 and LIST-FILES prints CR LF CR LF `UNKNOWN REMOTE SYSTEM NAME` CR LF, as SINTRAN K
   did for `LIST-FILES NOSUCH(SYSTEM).,,` (nd-lang `docs/measurements/cosmos-file-access-errors-d100-copy-
   2026-12-10.md`; test_fa_client `unknown_system`, failed before). Still stopping by name: COPY-FILE to
   an unknown system, and a known system whose link is down (neither measured). Whether this text is a
   command error to a mode or batch file is not measured.
5. A refused listing (any SINTRAN error), a listing with no file, a link that goes quiet: what SINTRAN
   prints is not measured.
6. `SYS(USER)` with no dot, `SYS.NAME` with no user, a quoted name in LIST-FILES, a version in the name.
7. Whether the system name printed is the one typed or the remote's own name: the same in every
   capture; the typed one (in capitals) is printed.
8. The command waits for the listing on the host's thread (`MonFaClientHost.pump`); sintranx does not
   install a host yet, so in sintranx a remote name stops by name until it does.

## M90 - The COSMOS file server *FA-SERVER on the XMSG kernel: read, write and a refused open built; the rest stops by name (open, 2026-12-09)

`src/cosmos/mon_fa_service.h` hosts libxmsg's `cosmos::server` (`src/libcosmos/fa/fa_server.h`, external/libxmsg at
6845ac2) on the XMSG kernel as task `MON_FA_TASK`, with its storage on the file layer. Switched off (the default)
it names nothing. On: the port is named `*FA-SERVER` through XROUT (XSNAM); each connect letter gets a session port
of its own, from which the confirm and every later message go, XFSND with XFSEC from a buffer of the message's
length (on the wire 82/84, XMCSM the length, as D102's frames in RetroIO
`DOC/captures/FA-READ-WRITE-2026-08-04/capture-open-error.txt`, e.g. the confirm from port 06B6h). After the close
(07C0) the session port is closed. Files are opened as the reserved user (a session record per seat, the user
name read as in a file spec, so `SYS` is SYSTEM as D102 accepted it), the password checked against the user's
SINTRAN word (`ndfs.password`).

Messages longer than one frame (a 1032-byte file data message) cross the network both ways since 2026-12-09:
`mon_xmsg_net.c` takes up to two frames (`XMSG_DG_MAX_BODY`) and libxmsg's node splits them into a first fragment
(0Ah, Flags2 and XMCSM the total length) and a continuation (0Ch, Flags2 594) and joins them on the way in.
`test_xmsg_net` part 4 (4 checks failed first): the two frames sent equal RetroIO
`DOC/captures/FA-READ-WRITE-2026-08-04/capture-read.txt` lines 88 and 89 byte for byte but Flags1, the port words
and the checksum, which are per run; the same message from the other side reaches the program whole.

Built and proven (`test_fa_service`, 6 checks failed first): the read (PATCH-FILE:OUT, 17905 bytes, nine blocks),
the write (WRTEST1:OUT created, 17905 bytes set at the end, the bytes in the root equal the client's), and the
refused open (056B, answered 002Eh) of libxmsg `extras/tests/vectors/fa_*.h`, fed through the kernel
(`mon_xmsg_net_letter`, XROUT, `mon_xmsg_net_deliver`): every message equal to the real server's, in order, but the
named bytes below.

The open forms of a real SINTRAN's COPY-FILE against libxmsg's server (libxmsg
`extras/docs/cosmos/file-server-design.md` section 5.4, D100 live 2026-12-09) since libxmsg 6845ac2: the user in
front of the name (`(SYSTEM)RCLIVE:TXT`, split by libxmsg into the job's user), the create quotes after it
(`(SYSTEM)"NAME:TYPE"`), access `V` on a read and `E` or `2` on a write. The user must be the reserved one; it is
then opened as before. `test_fa_service` (4 checks failed first): the read capture with its open made
`(SYSTEM)PATCH-FILE:OUT'V`, the write capture with `(SYSTEM)"WRTEST2:OUT"'E`, and `(GUEST)` in front stopping.
What field 3 held in those live opens is not written down in libxmsg's notes: `V` is taken with field 3 = 0 and
`E`/`2` with field 3 = 1 as the captured read and write; any other pair stops by name.

A private D100 copy against sintranx (nd-lang `docs/measurements/d100-copy-cosmos-fa-2026-12-09.md`, every frame
listed there) changed three things on 2026-12-09 (`test_fa_service`, the D100-copy part, from those frames; 24 checks
failed first; the L and C open checks then changed from a reply to an ended conversation, and back to a reply
by the item on field 3 below):
- **A case not built now ends that one conversation, not the server.** What a real `*FA-SERVER` answers to such a
  request is not known: RetroIO's server answers an error of its own choosing, which libxmsg's design doc section 7
  lists as not to be copied as fact. So no reply is made up: the conversation's open file and session port are
  closed, its seat is given back (`fa_server_forget`), the reason goes to the log (warning) and to
  `mon_fa_service_ended`, and the other conversations are served. Before, one open stopped the whole server, and
  every client waited 5 minutes for "NO ANSWER FROM REMOTE SYSTEM". The client of the ended conversation still
  gets no answer for it; a message from another system to a port word not open in the XMSG kernel is refused with XEIMA by the
  network layer (M79 item 6); that the closed session port is such a port word was not checked here.
  The send faults and the session-port checks still stop the whole server.
- **Read or write comes from field 3 and the create quotes, not from the access character** (2026-12-09, after
  the L/C/H stops above). The character after the apostrophe varied L, L, C, H on read opens of one COPY-FILE form
  (`V` against libxmsg's server, `T`, `U` in the captures), so it does not choose the access. RetroIO's file
  server reads it the same way: `src/RetroIO.Protocols.Xmsg/src/Fa/FaOpenFileCodec.cs:87-92` discards the byte
  after the apostrophe as an unused tail, `:125-130` opens for write only when field 3 = 0001; its tests
  (`tests/FaOpenFileCodecTests.cs:37-46`, `:61-69`) use the captured read open (`'T'`, no field 3) and write open
  (field 3 = 0001); a real D100 read a 12690-byte file off that server and wrote it back byte for byte on
  2026-08-06 (`FaServer.cs:49-53`, `FaOperation.cs:184-188`; imported into RetroIO in 209c02c4, the earlier
  history squashed in NDInsight 9966e765). Now: no quotes and no field 3 is a read, quotes and field 3 = 0001 a
  create and write, any other mix ends the conversation by name (not seen). What the character means to SINTRAN
  is still not known (libxmsg BUGS.md C1). `test_fa_service` from the L, C and H frames: L is served (file number,
  45 bytes), C and H are refused with 46; 6 checks failed first. The request token (D77E, D79B, D761) is not read.
- **Conversation numbers go on across a restart of the service** (the same `MonFaService` record): two
  conversations both had 0042 after a restart. A real server counts up across conversations (0042..0045 on
  different days, RetroIO `FaServer.NextConnectionNumber`); what it does across its own restart was not measured.
  Across a restart of the program the number still starts at the configured one.

Open, each ends its conversation by name (no answer goes to the client):
- **An open that names another user than the reserved one**, or a user USERS.JSON does not name.
- **The object entry of file information is the file layer's, not the real one.** The read capture's entry of
  PATCH-FILE:OUT has header 9303h, versions 0017h, access 04F7h, file type 0008h, device 0240h, object 0017h, opens
  1 and 2, three dates, 9 pages, `000045F0` where the bytes in the file (45F1h) stand, and `40008F82` last; ours
  comes from `mon_file_object_entry` (M48). The test compares only the name and type in it. Settled by: a
  measurement of what each word is on a file whose facts are known.
- **The directory walk** (LIST-FILES, FILE-STATISTICS): next entry, directory entry and user name built (below);
  the listing capture still stops at its first job, as its root has no user indexes. Read off libxmsg `extras/tests/vectors/fa_list_d100_d102.h`
  (D102 server, 49 files) and `fa_stat_d102_d100.h` (D100 server), the job order is: next entry, 42-byte directory
  entry, user name, then next entry again until the reply A2 00C5. What each job needs, and what stops it:
  - *Next entry* (`FA_JOB_NEXT_ENTRY`): **built 2026-12-09** (`mon_file_walk_entry`). The request's index is
    the first object index to look at (FFFF the start), the reply the next file at or after it, error 197 (C5h)
    after the last. The 64-byte entry is the object entry as the object file holds it, but the file pointer.
    Checked word for word: the D100 statistics capture's entry of SINTRAN:DATA against the same entry on the
    private D100 copy's disc (BIGDISK0-K-100.IMG, ndfs-py), and the rules below against all 910 entries of that
    disc and the 49 of the D102 listing. Header: bit 15, and bit 12 exactly when the last write date is not 0
    (910 of 910; 9000h/8000h); bit 13 (A000h) only on COSMOS-SPOOLING, a spooling file, not built. File pointer:
    the stored pointer's high 16 bits (4000h indexed with pages, 0000h for an empty indexed file and every file
    that is not indexed) and the low 16 bits 78DAh, as both real servers sent on every closed file; what 78DAh
    is, is not known. Bytes 32-33 are 0 (905 of 910 on the disc; 0004h/0005h on five, not known why).
    `test_fa_service` statistics: our walk entry equals the real one byte for byte (3 checks failed first).
    Pages of an indexed file (owner's decision 2026-12-09): a host file is taken as a SINTRAN indexed file;
    its pages are `ndfs.pages_in_file` from its side file when there, else its bytes rounded up to whole
    2048-byte pages (`mon_file_host_pages`). The server stores that count in the side file at the close of a
    file it wrote (`mon_file_store_pages`). On a real disc 34 of 374 indexed files differ from their bytes
    rounded up, so the count of a file the host put in is this rule's, not SINTRAN's. `test_fa_service` (7
    checks failed first): WRTEST1:OUT's side file holds 9 pages after the write; the D100-copy walk names
    PATCH-FILE:OUT with 9 pages and pointer 400078DAh and goes on. Still ends the conversation by name: a date
    or open count the side file does not hold, a file open now, a terminal/peripheral/spooling/tape file, a
    user with no index, a walk name that is not empty and not a whole NAME:TYPE (only those two forms were
    captured).
  - *Directory entry* (`FA_JOB_DIRECTORY`): **built 2026-12-09** by the owner's decision. D102 and D100 both
    answered D0 01 02 40 00 00 05 40 00 00, the pack name `PACK-ONE'` in 16 bytes, then 400048FCh, 400048FEh,
    00004824h (object, user and bit file pointers) and the unreserved pages (0000347Eh on D102, 00003FD2h on
    D100). The client reads only the name: NDInsight
    `SINTRAN/XMSG/DOC/CARVE-FA-GETDIRENTRY-CLIENT-USE-2026-12-09.md` section 7 (the File-User's routine 034540
    and its byte loop 041145 load bytes 10 up to the first `'`; nothing else of the 42 bytes). Ours: bytes 0-9
    are 0, the name `PACK-ONE'`, bytes 26-37 are 0, bytes 38-41 a 1 GB ceiling (524288 pages) less the pages
    all files of the root hold (`mon_file_pages_used`). Only directory index 0; another ends the conversation by
    name. `test_fa_service`: the statistics capture runs to its end, the entry compared with those bytes put to
    ours (524198 for the test root's 90 pages). A user program that reads the 42 bytes itself would see the
    zeros; none was found in the carve (section 7.7).
  - *User name* (`FA_JOB_USER`): **built 2026-12-09**. User 0 answered `SYSTEM'` on D102 and D100; the
    request names no directory, and the file layer has the one directory PACK-ONE, so the number is looked up
    there, only when every user of USERS.JSON has directory index 0 (else it ends by name). A number no user
    has ends by name (the answer was not captured). The bytes after the name in the real slot equal bytes 7..15
    of the directory entry sent just before; libxmsg sends zeros there (libxmsg's part), and `test_fa_service`
    leaves those bytes out of the compare by name.
- **The token** on replies and first data messages: D102 used 90BBh (four captures), D100 9081h (one); how a real
  server chooses it is not known. It is a setting (`MonFaServiceConfig.token`), as is the first conversation number
  (`first_conversation`; real ones are small, 0004h to 0046h).
- **The file layer's access code** for an open is this emulator's choice (random read for `'T'` and `'U'`, random
  read or write for a `'W'` create with field 3 = 1); what the access characters mean is libxmsg BUGS C1. Any other
  access character, field 3 or quote form stops.
- Not in the captures, each stops: a reserve for an unknown user, a wrong password, a user with a hash and no
  SINTRAN word; an open while a file is open, of an existing file in quotes refused by the file layer, or refused
  with anything but 056B or an access-word error; a read past the end; session finished with a file open; a
  repeated letter; every seat taken; any message on the named port that is not a connect letter.
- How the real server names itself (its XSNAM letter) and whether it counts a log-in of the reserved user (enter
  count) were not traced: neither is done here.

## M89 - 267B TimeOut and an XMSG message: built for a background program; an RT program and the No Wait case open (2026-12-08)

Measured on lane 2 (nd-lang `docs/measurements/timeout-restart-flag-2026-12-08.md`, probes MONZE, MONZF, MONZG,
MONZH): a background program's restart flag (set by a message to a port it armed with XFWAK) ends 267B. Set when
the call starts: back at once, RestartReason -1 (MONZF 1). Set while the call waits: back at once, RestartReason 1
(MONZG 1, the message sent by an RT program 1573B units into the wait). D T X as loaded, the flag gone; a message
to a port not armed does not end it (MONZE, MONZG 2). Built (`test_calling` MONZF 1 and MONZG 1, each failed
first); this was the 6-second answer tick of COS-CONN-TO-E02 under sintranx.

Open, each stops by name or is not modelled:
- A flag left set by an earlier program: stops by name, as in 104B.
- A 267B after a 1B miss under No Wait (M68) ended by the flag: stops by name (what the No Wait early end does
  afterwards is not measured).
- An RT program: ndmonlib keeps no restart flag for RT programs, so a message to an RT program's armed port does
  not end its 267B. Not measured on lane 2. Settled by: a probe like MONZG with the waiting program RT-loaded.
- Measured but with no test (2026-12-27): the next wait running its whole time after the restart (MONZF 2,
  (764B,1) with the answer still queued), both waits running whole with the port not armed (MONZE 1 and 2), and the
  second (5670B,1) running whole with the port not armed although a message came (MONZH). ndmonlib has no clock a
  test can step: the waits are real host time (mon_clock_hold in slices), and these are 765B to 5670B basic units
  (about 10 s to 1 min) each. Settled by: a clock the tests can drive, then the three cases on it.

## M88 - 14B ClearOutBuffer: built for an ND-100 caller with T 1 on a plain console; the rest stops by name (open, 2026-12-08)

Measured on lane 2 (nd-lang `docs/measurements/connect-to-sintranx-lane2-2026-12-08.md` section 2, guest MON
trace): the real `COS-CONN-TO-E02` calls 14B at P=135066B with T 1 before it prints `-- CONNECTION TIMEOUT --`;
SINTRAN III gives the skip return with A 1, D 27B, T 1, X 4153B as loaded. Built (`test_calling` test_14B, failed
first): T 1 gives the skip return and changes nothing. On a plain console ndmonlib holds no output (every byte goes to
write_char as it is written). Open, each stops by name: any T but 1; T 1 on a TAD, whose driver
(`mon_tad_driver.c`) holds the text of the letter being made until 7RFI, so what COBUF does to that text is not
known; the ND-500 entry. Not measured: whether SINTRAN III throws away bytes still in its own output ring buffer
(the carve `014B-ClearOutBuffer` puts COBUF in one body with CIBUF, but the MON 14 -> COBUF link is not followed).

## M87 - 227B SetEscLocalChars on the ND-100: built for every terminal and the escape character 33B (open, 2026-12-10)

Measured on lane 2 (nd-lang `docs/measurements/escape-local-chars-2026-12-07.md` section ELOCB, probe ELOCB): T 1,
A the two characters (left the local, right the escape character): back at P+1 with A and T as loaded; 230B then
gives what was set. Built (`test_sessions` set_escape_local_chars, 3 checks failed first): the local character is
kept per terminal (`mon_set_local_char`) and 230B and the LOCAL key use it. Open, each stops by name: an escape
character other than 33B, a terminal other than 1, an RT program, the ND-500 form. Not measured: whether a new
local character then works as the LOCAL key (ndmonlib takes it so).

A terminal other than 1: built 2026-12-10. Measured on lane 2 from terminal 39, a telnet terminal of the same
machine (nd-lang `docs/measurements/escape-local-other-terminal-lane2-2026-12-10.md`, lane2-commands.sh with
LANE2_TELNET_PORT, after SET-AVAILABLE): ELOCA, ELOCB, LOCFA and LOCFB gave the same answers as on terminal 1 -
230B A 000033B, 227B and 230B as set, 276B the skip return with A 0, and the NUL typed in a 267B wait went to
the handler. SINTRAN keeps the two characters per terminal in the input datafield word CESCP (-16B), set at start
from one value ZCESCP for every terminal (NPL PH-P2-OPPSTART.NPL, MP-P2-TERM-DRIV.NPL). 230B, 227B, 276B and the
LOCAL key now work on any terminal, kept in the session record (device 1 is the own terminal); `test_sessions`:
7 checks failed first. COS-CONN-TO-E02 (CONNECT-TO) stopped at 230B on a terminal other than 1 in sintranx.
Still open, stops by name: a program with no terminal (230B, 227B, 276B). Not measured: a TAD (remote) terminal.

## M86 - 200B XFWRI after a whole XFREA: the whole-message-read flag, built for programs (open parts, 2026-12-07)

Measured on lane 2 (nd-lang `docs/measurements/xmsg-tadadm-functions-2026-12-06.md` section MONZC, probe MONZC):
after an XFREA that read the last byte, the next XFWRI sets the length to 0 first (Communication Guide
ND-60.134.2 4.3.2.4); after a part read it does not; an XFWRI at -1 after a whole read went to byte 0. ndmonlib
kept the old length, so COS-CONN-TO-E02's 13-byte TAD letter, written into the 94-byte banner message it had read
whole, went out 94 bytes long and the TAD driver refused it.

Built (`test_xmsg`, 5 checks failed first): `mon_xmsg_user_read` / `mon_xmsg_user_write`, used by the 200B door
(and so 512B, 513B). XROUT, TADADM and the TAD driver keep the plain calls: they work on the buffer as a program
with direct access does, and their answers were measured with the old length kept (MONXE, MONXJ, G513D).

Open (not measured): a read of 0 bytes; whether the flag goes with the message when it is sent and received
elsewhere; whether a later part read clears it.

## M85 - 200B XFSND to magic number -1: built for a received message, two answers open (2026-12-07)

Measured on lane 2 (nd-lang `docs/measurements/xmsg-tadadm-functions-2026-12-06.md` section MONZA, probe MONZA):
P2 and P3 each sent a message to P1; P1 received both, set the FIRST one current again with XFSCM and sent it
with XFSND 021014B, A D -1: T 1, A 1, D X as loaded, and it reached P2 - the message's own sender, kept in the
message (the Communication Guide's FROM-PORT), not the port the task received from last. ndmonlib kept "the
last sender" per task and the ND-100 door stopped every -1 by name; COS-CONN-TO-E02's ESCAPE handler (XFSCM of
the message its TAD port sent, XFWRI, XFSND 021014B to -1) stopped there.

Built (`test_calling` MONZA, 2 checks failed first): `mon_xmsg_reply_magic` gives the current message's sender
for a received XMTNO message; the kernel's -1 and the 200B door use it.

Open:
- A message from XFGET that was never received, sent to -1: lane 2 put it on the sending port itself as type 2
  (XMROU) (MONZA U to W). Not understood; stops by name. So does -1 for a received XMROU or XMTRE message, and
  -1 with no current message. A received XMTHI message to -1 is built (probe MONZD: to its sender, as XMTNO).
- The second of two XFSND 14B to the same port (MONZA L, with the first message still queued there) answered
  A 2, the first A 1; ndmonlib always gives A 1. Whether A is the queue length at the receiver is not shown by
  one case.

## M84 - ESCAPE into a user escape handler (300B) of an ND-100 program (built for 1B and 267B 2026-12-07; open parts)

Measured on lane 2 (nd-lang `docs/measurements/user-escape-nd100-2026-12-07.md`, probes EUSLA, EUSLB, EUSLC):
300B and 301B give the skip return with A 0. An ESCAPE typed while the program waited in 1B (EUSLA) or in
267B TimeOut (EUSLB) went to the handler with A 4, T 4214B, X the handler's address, L 177777B, D the
program's own D (EUSLB, D 6 loaded); the call did not come back. Two ESCAPEs typed while it waited in 200B
XFRCV with XFWTF on an empty port (EUSLC) did nothing in 80 s.

Built (`test_sessions` escape_to_handler, 2 checks failed first): `mon_escape_handler_take` and
`mon_console_escape_to_handler` mark the call `MonContext.escape_to_handler` with P and the registers; 1B
does it for the ESCAPE it reads, 267B on every entry (so in every slice of its wait). The call is not
committed. nd100x's run library sets P, A, T, X, L from them and leaves D and B.

Open:
- 503B with a handler on: stops by name. 503B is an ND-500 call (lane-2 probes of it are PLANC-500 programs)
  and the ND-500 form of 300B and the handler entry are not built.
- 310B: an ESCAPE after bytes already read in the same call stops by name (only an ESCAPE first in the wait
  was measured).
- What an ESCAPE typed in an XFRCV wait does once a message comes; a second ESCAPE in the handler; ESCAPE
  while computing with no handler on (its text, M82).
- The ND-500 form (nd500x run library): not built.

Built 2026-12-08 (nd-lang `docs/measurements/user-escape-nd100-2026-12-07.md` section 3, probes EUSLD and
EUSLE on lane 2): ESCAPE in a 310B wait and while the program computes went to the handler with the same
registers (A 4, T 4214B, X the handler, L 177777B, D the program's own D 6). D in the 1B case is the
program's own: probes LOCFC and LOCFG, which never load D, show the same 3777B. `test_sessions`
escape_to_handler (1 check failed first, 310B); `mon_console_computing_to_handler`, which nd100x's run
library calls between slices.

The LOCAL character (2026-12-08): nd-lang probe LOCFB on lane 2 typed terminal 1's local character 0 into a
267B wait with a 276B EnableLocal handler on; the program went on at that handler with the same registers
(A 4, T 4214B, X the handler, L 177777B, D its own). Built (`test_sessions` local_to_handler, 2 checks failed
first): `mon_console_local_to_handler` in 267B.

2026-12-08, probes LOCFC to LOCFG on lane 2 (nd-lang `docs/measurements/local-function-2026-12-07.md`): the
LOCAL character with a 276B handler on went to the handler with the same registers in a 1B wait (LOCFC), a
310B wait (LOCFD), a loop of 313B calls (LOCFG: 313B never counted the character) and while the program
computed (LOCFF); in an XFRCV XFWTF wait on an empty port nothing happened in 60 s (LOCFE). Built
(`test_sessions` local_to_handler, 4 checks failed first): 1B and 310B take the handler, the terminal
driver (`mon_tin_arrive`) leaves the character in the console for it as it does ESCAPE, and
`mon_console_computing_to_handler` serves the computing program. Open: a terminal other than 1 (M87, 276B
stops by name there); 503B (ND-500 only); what the character typed in an XFRCV wait does once a message
comes.

Built 2026-12-27 (audit): the ND-500 entry of 300B (mon_300B_SetEscapeHandling) set the handler and gave the
normal return, although no ND-500 300B was measured and the manual's 300B page says ASSEMBLY-500 "Not available"
(405B USTBRK is the ND-500 form). It now stops by name, as 302B and 303B do from the ND-500. test_mon_handlers
test_nd500_300B_stops, 2 checks failed first. The file's out-of-date head comment is corrected.

## M83 - 303B ELOFF and 302B ELON: the flag, the kept ESCAPE and the kept LOCAL are built (open, 2026-12-07; ESCAPE built 2026-12-22, LOCAL 2026-12-27)

Measured on lane 2 (nd-lang `docs/measurements/escape-local-off-2026-12-07.md`, probe ELOFA): from an ND-100
background program on its terminal, 303B and 302B give the skip return with A 0, twice in a row too. Built
(`test_sessions`, 4 checks failed first): 303B sets and 302B clears the terminal's FLAGB 5ESCLOFF
(`mon_set_escape_local_off`). COS-CONN-TO-E02 calls 303B at its start (P 131041B).

Built 2026-12-22 (nd-lang probe M2EL, lane 2, run twice with the same result): an ESCAPE typed while a
program computes after 303B did not break it; the program went on, printed its next letter, and at 302B the
call did not come back, no USER BREAK line was written, and the @ prompt came (NPL ELON: 5WESC set and no user
escape handler, XBRTWT). Here mon_console_poll_user_break takes the ESCAPE and keeps it
(MonSession.escape_kept), and 302B ends the program (mon_end_program). `test_sessions`
escape_kept_while_escape_local_off, 2 checks failed first. An ESCAPE typed after 302B broke the program at once
as before (USER BREAK AT 47B in the busy loop).

Open:
- A LOCAL typed while 5ESCLOFF is set: built 2026-12-27. Lane 2, new-planc probe M2LO (boot 532, WSL
  ~/mlow-keep/b532-transcript.txt): with a 276B handler on, the LOCAL (NUL) typed in a busy loop after 303B was not
  taken; the loop ran to its end, the program printed B, and at the 302B it went on at the handler (its E line came
  before the 302B's N or S, which never came). The handler got A 0 and D T X L as at the 302B call (D 3777B, T 1,
  X 27514B, L 33B). mon_console_computing_to_handler now takes and keeps it (MonSession.local_kept), and 302B goes
  on at the handler with A 0 and the call's T X L. `test_sessions` local_kept_while_escape_local_off, 3 checks
  failed first. Not measured, stop by name: a LOCAL typed in a wait (1B, 267B, 310B) while off; a 302B with both
  an ESCAPE and a LOCAL kept; a 302B after the 276B handler was turned off since.
- With 300B's user escape handler on, NPL goes on at the handler at 302B: not measured, stops by name.
- Not measured, left as they were: whether the bytes typed before the kept ESCAPE are thrown away; an ESCAPE
  typed during a read (1B and the other input calls) after 303B; what 321B function 7 reads in the next
  program, and the background termination commands, after the end at 302B; whether a kept ESCAPE outlives
  the end of the program.
- Error 314B "INPUT WHILE ESCAPE/LOCAL OFF IS ILLEGAL" (error text table): when SINTRAN gives it is not
  known; not given here.
- A program with no terminal (NPL: 33B) and the ND-500 form: stop by name.

## M82 - The end of a program: terminal strategies and the user break (built 2026-12-07; open parts)

Measured on lane 2 (nd-lang `docs/measurements/terminal-settings-program-end-2026-12-07.md`): 3B -1 and 4B 1 do not
outlive the program, ended by 0B or by ESCAPE; ESCAPE while the program waits in 1B prints
`USER BREAK AT` and the address of the MON 1, right-aligned in 8 characters, then `B`.

Built (`test_sessions`): `mon_terminal_program_end` puts the echo and break strategies of the session's terminals
back (2 checks failed first); nd100x's run library calls it at every end of an ND-100 program (nd500x does not: not measured). MonContext.user_break is set when ESCAPE ends
a program waiting in 1B, 310B or 503B (1 check failed first, 1B; 310B and 503B set it the same way, not tested
here); the run library ends the run as a user break, with no dump.

Open, not measured:
- Whether SINTRAN III puts the strategies back at the program's end or when the command processor reads its next
  line. Here: at the end, so a program started by another (70B, 317B) starts with the defaults too.
- An ND-500 program, an RT program, a device other than 1, strategies other than -1 (3B) and 0 and 1 (4B); the
  tables of strategy 7 (kept here).
- An end by a fault or a stop by name: the strategies are put back too here.
- ESCAPE outside a MON call (the program computes): its text.
- ESCAPE in 310B and 503B: the text is taken to be the 1B one (USER BREAK AT the MON's address); only 1B was measured.

## M81 - 44B GetUserEntry and the enter count: built as measured, five cases not measured (open, 2026-12-07)

Measured on lane 2 (nd-lang `docs/measurements/user-entry-enter-count-2026-12-07.md`, probe MONUS): 44B gives
the 64-byte user entry. Byte 1, the enter count, is the number of log-ins of the user that have not logged out,
kept in the entry on the pack: SYSTEM 1 with nobody logged in as SYSTEM (and 1 on the stored pack), 2 with SYSTEM
on the console; LANE2 0 logged out, 1 logged in, 0 again after LOGOUT, and 0 after three log-ins and log-outs one
after the other; RT 1. The log-in writes its time into bytes 24-27.

Built (`test_sessions`, 7 checks failed first): `mon_config_user_entry` builds the entry from USERS.JSON
(docs/users-json.md, "The user entry"); `mon_session_set_user` adds 1 to `ndfs.enter_count` and writes
`ndfs.last_entered`, and its log-out takes the 1 off. A key that is not there stops 44B by name. COS-CONN-TO-E02
reads the entry of the user logged in at its start (sintranx headless run: 44B at P 135140B, buffer 4073B).

Not measured, left as named:
- 241B NewUser: whether it changes the enter count. It does not here (`mon_session_switch_user`).
- A count at 255 at a log-in, or at 0 at a log-out: left as it is.
- Bytes 42-45 of a user that has never logged in: the pack's LANE2 made by `ndtool --useradd` held 0 there, and the
  user index after its first log-in. Here always the user index.
- A user name of 16 characters: stops by name.
- A session that ends without LOGOUT (a window closed): the count stays, as a terminal that is switched off keeps its
  user logged in; not measured.

## M80 - TADs and TADADM: built as measured in three slices, the rest stops by name (open, 2026-12-07)

Source: nd-lang `docs/measurements/tad-login-lane2-2026-12-07.md` (lane 2, SINTRAN III VSX/500 L on
nd100x, CONNECT-TO from the same system; nd-lang commit 0692f651). Built:

- `mon_tad.h` / `src/support/mon_tad.c` (library mon): one TAD record per TAD number of the terminal
  list (lane 2: 768-777) with PORTNO, DFLAG, FLAGB, BSTATE, DBPROG, TINFO, TADTYP, FBSIZ and the
  partner; UNAFL with `mon_system_set_unavailable` and `mon_escape_refused` (terminal 1 never refused);
  the driver steps bind, ESCAPE (background program given, then refused or ENTER), logged in, logged
  out, DISCONN - each leaving the datafield words of columns A to G of section 3.
- `src/tadadm/` (library mon_tadadm): START/STOP (word 110424), the free/busy answer to the routed
  connect letter, the short connect request with round-robin choice and the 28-byte answer, the FCh /
  FDh headers, the 28h user record, the @TADADM line of a bound TAD and the NOT POSSIBLE text.
- Test `tadadm`: both connections of the measurement, the TADADM bytes compared with the trace (33
  checks; did not build before, then 1 failed - the FBSIZ written over element 15h - now all pass).

Second slice (2026-12-07): `src/tadadm/mon_tadadm_service.h` (library mon_tadadm) runs TADADM as an
XMSG task of its own on ndmonlib's kernel (`MON_TADADM_TASK`), and the TAD driver's ports as a second task
(`MON_TAD_DRIVER_TASK`). The host hook is `mon_tadadm_service_run`, called on the thread that owns the
SINTRAN state after `mon_xrout_serve` and whenever the kernel's event counter moved. Built as measured:
the start-up (XFPRV, XFOPN, XFP2M, XFGET, the XSGNI letter sent XFSEC+XFROU, XSNAM `*TADADM` sent XFROU, the
answer read), the routed connect letter (free/busy written over it with XFWRI+XFRES, sent plain), the
connect request (XFREA, the TAD's port, XFP2M, XFM2P, the bind, the 28-byte answer written over the
request), the driver's first letter 18h, ESCAPE on a bound TAD into `mon_session_add` and `mon_login_begin`
with FDh to the partner, FCh after the log-in from TADADM's second port and the 28h record read there, FDh
after the log-out, DISCONN on the TAD's port, STOP-TADADM closing port 11B. XROUT now routes an XSLET whose
-2 is the local XMSG system name like one without it (section 6 steps 2-3). Test `tadadm_service` (87
checks; did not build before): one system with the lane-2 port numbers (11B, 12B, 13B, 14B), every
TADADM byte compared with the trace and the @TADADM line as printed; and two systems over mon_xmsg_net.

Third slice (2026-12-07): the TAD driver's messages on the TAD's port, from nd-lang
`docs/measurements/tad-driver-wire-2026-12-07.md` (lane 2 over an HDLC link, libxmsg as the caller; nd-lang
commit 2b13fd37). `src/tadadm/mon_tad_driver.h` (library mon_tadadm): one link per bound TAD (opened at the
bind) with a ConsoleIO and a `MonTerminalLink` (new in `mon_session.h`, `MonSession.link`, NULL on every
other terminal). What the TAD's session writes goes out as data letters (`00 00 <length>`, then
`type count bytes`), with the placement measured: 7ECKM/7BMMX at an odd offset (00 fill when even), 7SYCN at
an even one (00 fill when odd); a 7CESC or 7RFI ends a letter, and the letters after a 7CESC wait for 7CERS.
A read that finds nothing sends 7RFI (SNDRFI); the partner's 7BDAT (one line, ending CR) feeds the log-in or
the session's read. The partner's 7ESCA replaces the host call `mon_tadadm_service_escape` (removed): 7ESRS,
7RESE, 7RECO, 7RESE, 7RECO at ENTER, then the host gives the session (`MonTadadmService.host_fn`,
MON_TAD_EV_ENTER) and the banner letter goes (7BMMX 01 0000, 7ECKM 01, banner, 7SYCN 0002, CR LF ENTER,
7RFI); in a program one 7RESE and MON_TAD_EV_ESCAPE_PROGRAM; with 7CESC 00 in force 7EDRS only. The log-in
(`mon_login.c`) and LOGOUT (`mon_command_logout`) call the link at the measured places (7SYCN 0003, 7CESC 00,
7ECKM FFh at the password; 7ECKM 01, 7SYCN 0006, 7CESC 01 after OK; at LOGOUT CR LF and the date line with
no CR LF of its own (measured byte for byte 2026-12-08, see below), 7CESC 00, 7BMMX 00
0000, 7ECKM 00, 7CESC 00, CR LF --EXIT-- CR LF, 7SYCN 000Bh, end of letter, 7CESC 01) and print the same bytes
as before on a terminal without a link. With the link the log-in does not echo the name (the partner echoes
after 7ECKM 01). `mon_tadadm_service_logged_in` became `mon_tadadm_service_login_done`; new
`mon_tadadm_service_prompt` (7SYCN 000Ah, prompt, 7RFI). The partner's 7DUMM is taken with no answer; 7DCON
frees the TAD and closes its port (MON_TAD_EV_DISCONNECTED). FCh/FDh to a partner on another system are no
longer sent (sections 1-5 show none there). Test `tad_driver` (92 checks; did not build before): session 3 of
the measurement replayed on one system - every letter compared byte for byte, the host's date and
WHO-IS-ON lines in place of lane 2's; ESCAPE at PASSWORD; ESCAPE in a program; the stops below. Test
`tadadm_service` changed to drive ESCAPE and the log-in through the partner's letters (94 checks).

LOGOUT's first letter, measured 2026-12-08 (nd-lang `docs/measurements/tad-logout-lane2-2026-12-08.md`, lane 2,
libxmsg over HDLC and SINTRAN's CONNECT-TO on one system): 7BDAT of 34 bytes, CR LF and
` 09.34.47     16 DECEMBER   1988` with no CR LF after it, then 7CESC 00 - the bytes ndmonlib already sent.
CONNECT-TO on lane 2 shows `LOGOUT`, the date line and `--EXIT--`; the earlier note that only `--EXIT--`
shows came from a transcript that left the date line out. Test `tad_driver` now compares the whole
letter with the captured bytes at the measured clock (104 checks; that check fails when the date line is
taken out of `mon_command_logout`). Not measured: the date line in another month, LOGOUT with a parameter.

Still stops by name, or is not built:

1. **Choices in the second slice that were not measured** (each written at its place in the code):
   - the XFGET size TADADM and the driver use (128 bytes here);
   - how TADADM reads the XSGNI answer (the trace says only that it reads it); only an XRSOK answer is
     taken, anything else stops;
   - the XFSND form of the 28-byte answer (plain here; TADADM has four forms and the trace does not tell
     them apart);
   - the TAD's port is opened by the driver task at the connect request and closed at DISCONN: lane 2
     shows only that both connections got 13B and that PORTNO went back to 0 (INIBDR opening one when
     PORTNO is 0 is from the J source);
   - the send options of the driver's first letter 18h (the driver's own calls are not traced);
   - TADADM's second port (14B) is opened the first time FCh or FDh is sent; when lane 2 opened it was
     not seen; FDh after ESCAPE is sent from it too;
   - XFWTF of XFSND 121014B has nothing to wait for on a local port and is not given to the kernel.
2. **Two systems:** CONNECT-TO's letter form, XFSND 003014B (XFROU + XFSEC), to another system stops by
   name at the sending XROUT (only XFROU alone was measured going to another system, MONYQ); the test sends
   the letter that way. TADADM's 28-byte answer is written over the request, and a request from another
   system sits in a buffer of its own length here: the answer stops by name, because the size of that
   buffer in SINTRAN III was not measured (the wire measurement, section 1, shows that it holds the 28 bytes; its size is still not measured). FCh/FDh to a partner on another system are not sent (third slice) - formerly they stopped by
   name. The free/busy answer, the bind and DISCONN over the link are built and tested. ndmonlib has one
   MonSystem per process, and XROUT and TADADM read the system number, name and TADs from it: two
   systems in one process share it (the test takes the name away while the other system's XROUT serves).
3. **The TAD driver, what the wire measurement did not show** (`mon_tad_driver.c`, each stops by name):
   - 7NWRE (26h) from the partner (libxmsg never sent it; CONNECT-TO does);
   - a 7SYCN value other than 0002, 0003, 0006, 000Ah, 000Bh, 000Ch; what the values mean is NOT VALIDATED;
   - input editing keys (built 2026-12-07, nd-lang `docs/measurements/tad-del-keys-2026-12-07.md` sections 2
     and 6, `test_tad_driver` edit_keys, 12 checks failed first): logged in, keys without CR get 7RFI only,
     DEL and CTRL-A remove the last key and get 7BDAT "^", BS copies the rest of the previous line and gets
     it as 7BDAT, each then 7RFI (a 00 before the 7RFI when the 7BDAT ends at an odd place). Still stopped:
     DEL or CTRL-A on an empty line, BS with nothing to copy, keys without CR or edit keys while logging
     in, bytes after CR, input before a 7RFI, input under an echo strategy other than 01/FFh; BS and CTRL-A
     were measured at @ only (the driver applies them in every reader);
   - 7CESC or 7RFI at an odd place in a letter other than 7RFI after a 7BDAT, a letter longer than 7FBSI (264;
     that 7FBSI bounds it is NOT VALIDATED), more than four letters waiting for 7CERS;
   - 7ESCA with UNAFL set (the datafield step runs, the wire answer is not measured), 7ESCA while 7RECO is
     awaited or while logging in after ENTER, 7RECO or 7CERS with nothing out, any other partner type;
   - a wrong name or password on a TAD (`mon_tadadm_service_login_done` with right false);
   - the partner's set-up chain (7TMOD, 7TTYP, 7DESC, 7OPSV) is kept but not acted on: their meaning is NOT
     VALIDATED;
   - choices not measured: the driver's XMSG send options (plain; the frame flags 86h/92h/96h on the wire
     are not explained), the frame word at offset 12 (0108h), when TADADM sends 7POLL;
   - ESCAPE at the command prompt with no program running (only in a program and at ENTER were measured):
     the driver treats every ESCAPE after the log-in as in a program;
   - the prompt text: lane 2 sent `R@` after 7SYCN 000Ah; where the `R` comes from is not known - the host
     passes its prompt text to `mon_tadadm_service_prompt`;
   - the order of FCh/FDh on one system: they are sent XFSEC+XFHIP, so ndmonlib's kernel puts them first on
     the partner's port, ahead of the banner letter (FDh) and the OK letter (FCh); that order on lane 2 is
     NOT MEASURED - the trace shows they were sent, not where the partner found them among the driver's
     letters (`mon_tadadm_service.c`, test `tad_driver`).
   Not done in ndmonlib, for sintranx to wire: `host_fn` (session and log-in record at ENTER, the password
   check at MON_TAD_EV_CHECK then `mon_tadadm_service_login_done`, the command line at MON_TAD_EV_INPUT read
   from the session's console with its CR LF after the line, the program stop and prompt at
   MON_TAD_EV_ESCAPE_PROGRAM, the session's end at MON_TAD_EV_DISCONNECTED), the prompt before each command
   (`mon_tadadm_service_prompt`), `mon_tadadm_service_logged_out` after LOGOUT, and calling
   `mon_tadadm_service_run` whenever the kernel's event counter moved. Over mon_xmsg_net the replay stops at
   TADADM's 28-byte answer (item 2): the wire measurement shows that answer fitting over a 13-byte request
   from another system, but not the size of the buffer, so the stop stays.
4. **SYSTEM UNAVAILABLE**: the text's line ends, and what SET-AVAILABLE / SET-UNAVAILABLE print, were not
   measured; the commands are not in mon_command_run. Which command sets UNAFL at boot on the lane-2 pack:
   not measured; ndmonlib starts with UNAFL 0.
5. **TADADM cases read in the carve, not measured**: the full connect request (22B, 7LUN and 7PASS), a
   direct message that is not a 7CORQ, refusal codes 2 to 6, a routed letter not starting 0041h.
   Checked 2026-12-07 against NDInsight `SINTRAN/TAD/TADADM-CARVE.md` (a peer's summary, also RetroIO
   `TadOp.cs`): the full form `06 00 1B 00 1C 01 type 00 0B 02 tadno 11 02 pass FF 00`, the refusal
   `00 07 01 code` (6 wrong 7PASS, 4 no such TAD, 2 no free TAD, 3 the TAD did not stay taken) and the 7PASS
   value from SINTRAN's SINADD word 0 are READ in Ghidra in TADADM version K, not measured on lane 2's
   version L (whose addresses differ, measurement section 4). Code 5 and what clears the word behind code
   3 are NOT VALIDATED there, and what SINADD word 0 is on lane 2 is open. So all of it stays stopped by
   name until a caller sends the full form on lane 2 (or a refusal is provoked there) and it is measured.
   The success answer measured on L is 28 bytes: the 4-byte head and a 24-byte block (7CORS five bytes,
   then 1F, 7LUN, 15h elements), which is the 24-byte accept of RetroIO's notes.
6. **@TADADM**: the heading, a free or disabled TAD's line, a partner on another system, and the line ends.
7. **ESCAPE** on an unbound TAD, a second ESCAPE at ENTER or logged in, no background program left.
8. FLAGB bit 15 is cleared at the bind here; whether the bind or the next ESCAPE clears it was not told
   apart. The 28h record's exact bytes are not in the measurement file (elements only); the parser takes
   a 00 between elements as fill (the 67-byte length needs one) - an inference.

## M79 - XMSG to and from another system: built as measured, the rest stops by name (open, 2026-12-06, second slice 2026-12-07)

**A full send window, 2026-12-09** (nd-lang `docs/measurements/d100-copy-cosmos-fa-2026-12-09.md`, the rerun):
sintranx's file server stopped on its first 1032-byte data message to a private D100 copy, and CONNECT-TO
stopped at MON 200B, both with "the link to system 100 has no room for a message now (window full): waiting
for it is not built". Built: a message the link has no room for (libxmsg answers XMSG_EAGAIN: the LAPB send
window is full, a long message's two slots are not both free, or another session holds the staging buffer;
or all 16 pending slots wait for their XMSG acknowledgement) waits in the link's queue and goes, in the order
sent, when an acknowledgement opens room; the XFSND answers at once, as without XFWT (COSMOS Programmer Guide
ND-60.164.3, XFSND/XFRTN options: only XFWT on a secure message suspends the sender), and as RetroIO's LAPB
layer queues a frame for a full window (`LapbLayer.cs` SendInformation). Test `xmsg_net` part 7 (peer
acknowledges nothing: two of five 1032-byte messages go, three wait, then all five arrive in order; 5 checks
failed first). Still stops by name: a two-frame message on a link whose send window is under 2 frames (libxmsg
puts both fragments in the window together; one by one is not built); more than 16 messages waiting.
NOT VALIDATED: why the window was full at the first data message on the D100 copy (D100's announced window,
or no acknowledgement from it), and which ndmonlib commit between 2d5bd01 and ee63222 made CONNECT-TO meet it:
the stop text is older (88e293a); the range holds cb566ec (XEIMA refusals, each a 14-byte frame in the window)
and the libxmsg pin 18bad97 (LAPB resends on T1, 9a9bb7e). No frame log of the run was found to settle it.

**Third slice, 2026-12-08** (nd-lang `docs/measurements/connect-to-remote-lane2-2026-12-08.md`: the real
CONNECT-TO between two linked lane-2 SINTRANs, every frame). Built:

- XMCSM is the size of the message's buffer, sent from `x->size` and kept as the size of a received
  message; it was the body length only because the probes reserved exactly the body. Measured: 0400h
  (CONNECT-TO reserved 1024), 0108h (264), 0008h for a 6-byte 7DCON (8).
- A secure XSLET to another system is forwarded as the non-secure one (86h/E4h). The remote XROUT
  takes -2 naming its own XMSG name. Received role 40h gives T 1, 54h T 3.
- TADADM answers a connect letter from another system without reading it (M80), and its 28-byte
  answer now fits over a request from another system.

- A letter from another system to a name nobody holds goes back as measured (frame 1094.141: byte 1 =
  02, 86h/60h, both sub-header addresses the sender), sent with libxmsg's
  `xmsg_node_send_commit_forward` (pin ca85f9e); the sender's program gets T 2 (XMROU) with its own
  address (`xmsg_net` section 6, failed first). A frame with another system as source that is not a
  returned or forwarded letter stops by name.

Still stops by name, each named:

- **The role byte (40h/54h/94h) and frame flags (82h/86h/92h/96h), read in the carve 2026-12-08, not built.**
  Segment 076 S3XMK (NDInsight `tools/sintran-segment-carver/versions/L-VSX-500/re/segments-ref/076-S3XMK/`).
  Read: MFSND 125472B-125514B builds the word at B+135B from the old word AND 177000B (bits 9-15 kept), then
  the word at B+67B (taken to be the caller's T; where B+67B is stored was NOT read): T bit 9 (XFSEC) sets
  04h, T bit 13 (XFHIP) sets 10h, T bit 12 (XFBNC) sets 08h; bit 6 of word 1 of the block B+65B points to sets
  40h (that block is not decoded); 125547B-125555B set 20h when word 11 of that block equals B+62B. YSEND
  131571B-131725B always sets bit 10, and sets 80h when 04h is set and T bit 15 (XFWTF) is clear. That gives
  94h for XFSEC+XFHIP without XFWTF (measured 94h) and 14h for 121014B, measured 54h: the 40h needs the B+65B
  block's bit, not read. The code that puts this word into the frame bytes and the flag byte was NOT found
  (the best lead: XHNRR 134612B passes B+135B through the pointer at 134635B = 121613B). Nothing built from
  this. Settled by: following 121613B to the frame build, or a lane-2 probe set varying each XFSND option
  with the wire logged.

- TADADM's FCh/FDh buffer: lane 2 sent FD to another system with XMCSM 0006h, a 6-byte buffer by the
  rule above, but with a 6-byte buffer the real CONNECT-TO on the same system then does an XFWRI into
  that message and gets XMSG error -21 (sintranx connect_to_app). So either CONNECT-TO does not write
  into it on lane 2 (this kernel's current-message state differs), or the rule does not hold for it.
  Not resolved; TADADM keeps its 128-byte buffer (`SVC_BUFFER`, not measured). Settled by: lane 2,
  CONNECT-TO on one system, the guest MON trace of its calls after reading FC/FD.
- TADADM's FCh/FDh and other systems (nd-lang `connect-to-sintranx-lane2-run2-2026-12-08.md` sections 5 and 6):
  FD to a TAD partner on another system comes about every 57 s while the TAD stays connected (57.19 s and
  57.05 s measured, the first 11.9 s to 51.1 s after the TAD opened; none after 7DCON); `to_partner` sends none
  there, which the real CONNECT-TO did not mind (it logs out and comes back to @ either way). After FD,
  CONNECT-TO only reads it (XFRCV, XFREA 6 bytes, release) on lane 2 and on ndmonlib: the -21 above came from
  the XFWRI of the 28h record into FCh, whose buffer size is not measured; FD's 6 is.
  **Read in the carve** (NDInsight `tools/sintran-segment-carver/versions/L-VSX-500/re/segments-ref/036-S3TAD/036-S3TAD.asm`,
  segment 036, SINTRAN III VSX/500 L; read, not run):
  - TADADM's FD words are its own data at 110641B-110644B (`000000 000002 176400 000006`), sent by the routine
    at 115144B (XFGET, XFSCM, XFWHD, XFSND). Its XFSND T is built at 115173B-115176B: `SAT 14`, then BSET bits
    15, 9 and 13, so T = 121014B = XFWTF + XFSEC + XFHIP (`mon_xmsg.h` bit names). The role 54h and frame flags
    82h seen on the wire are set by the XMSG kernel, not in this segment; how T 121014B becomes 54h (a probe's
    XFSEC + XFHIP without XFWTF gave 94h) is not read.
  - The step routine is entered at 114715B (return word 114714B); the caller runs it again and again. Each call:
    the walk index is 111146B, its limit 111145B (both -1 at start, 113244B-113246B). If index = limit, index
    becomes -1. If index is not -1: X = the list word at 110645B + index, index + 1, A = the table word at
    110425B + X; A = 0 returns at once, else after the check at 110006B the call goes through the pointer at
    114773B to 115144B (one FD) and returns, with no wait. If index is -1: `MIN` the counter 111147B; when it
    reaches 0 the routine at 115005B runs (counter = word 111150B = 177754B = -20, then the list at 110645B is
    rebuilt from the 137B-entry table at 110425B and the limit set to its length, index 0); then, both ways,
    110210B and `MON 104B` with A = 111151B, a parameter list `111153B, 111154B` holding 3 and 2: HOLD 3
    seconds (104B YAML: unit type 2 = seconds). The counter starts at -20 at 113247B-113250B as well, and
    nothing else in the segment writes 111150B.
  - So the code gives one FD walk per 20 HOLDs of 3 s, 60 s nominal; the measured step is 57.19 s
    (57.19 / 3 = 19.06). Lane 2's trace agrees with a 3 s HOLD loop (162 calls of 104B at P=114762B in the
    run of `tadadm-fd-poll-lane2-2026-12-08.md`, about 475 s). What makes the step 2.81 s shorter than 60 s
    (a HOLD that ends early when a message reaches the XFWAK-armed port, the HOLD's own rounding, or something
    else) is NOT MEASURED, so the timer is not built: building 20 x 3 s would not give the measured step.
    Settled by: lane 2, the guest MON trace with host times of every 104B call and its return between two FDs.
  - **Measured with no partner, 2026-12-08** (nd-lang `docs/measurements/tadadm-hold-loop-lane2-2026-12-08.md`,
    one lane-2 machine, START-TADADM, no link, host-timed guest MON trace): TADADM's 104B at P=114762B came
    every 2.992-3.001 s (102 calls over 303 s), and every 20th call (T 000137B) was 59.999 s from the next:
    20 x 3 s = 60.0 s exactly as the carve. So the 2.81 s is neither the HOLD's rounding nor the emulated
    clock; it appears only with a partner on another system. 
  - **Measured with a partner and BUILT, 2026-12-08** (nd-lang `docs/measurements/tadadm-fd-step-lane2-2026-12-08.md`,
    two linked lane-2 machines, host-timed trace on B): no HOLD ends early (every 104B 3.000 s); between two FDs
    there are 19 HOLDs, and the walk starts as soon as a HOLD ends (XFGET A 6, XFSCM, XFWHD, XFSND 121014B from
    port 11B; 0.1-0.2 s to the next HOLD). The carve says why: 115005B ends with `MIN` on its own return
    address when the list is not empty, so the call that makes the list returns into the walk (114735B) and
    does not HOLD. A round is 19 x 3 s + the walk with TADs, 20 x 3 s without. Built as
    `mon_tadadm_service_tick` (`src/tadadm/mon_tadadm_service.c`; the host calls it with its milliseconds):
    the counter from -20, FD with a 6-byte buffer from TADADM's port for every bound TAD whose partner is on
    another system; test `tadadm_service` (FD at 57 s and 114 s after the first tick, received as T 3),
    failed first.
  - **XFWTF's wait measured and BUILT, 2026-12-08** (nd-lang `docs/measurements/tadadm-fd-xfwtf-lane2-2026-12-08.md`,
    three FDs): the FD's XFSND 121014B returned 1 ms after the other system's acknowledgement datagram of
    that message, 0.19-0.20 s after the call, and the next round's 19 HOLDs count from that return (56.988 s,
    57.000 s send to send-return). Built: the network table has `unacknowledged` (messages to a system not
    yet acknowledged, and the time of the last acknowledgement); the tick walks one FD at a time and starts
    the next HOLD at the acknowledgement's time. Test `tadadm_service` (HOLD after the FD ends 3 s after the
    acknowledgement, second FD 19 HOLDs after it), failed first. Not measured: what happens when no
    acknowledgement comes (the walk waits).
  - **Which TADs the walk takes, read in the carve** (same file, section 2): 115005B lists every TAD whose
    table word (110425B+X) and 110006B value are non-zero and whose partner's XFM2P returns T >= 0, grouped by
    the partner's system; no system-number test anywhere. So a partner on this system would get the poll FD
    too. MEASURED and BUILT 2026-12-08 (nd-lang `docs/measurements/tadadm-fd-local-lane2-2026-12-08.md`): with
    CONNECT-TO to its own system, lane 2's TADADM sent the FD to that TAD every 57.000 s (four sends, from its
    port 11B, XFSND 121014B returning in the same millisecond, CONNECT-TO reading it as T 3); the fourth came after the
    LOGOUT on the TAD and another program read it (not followed). The tick now walks every bound TAD and waits for an acknowledgement only
    when the partner is on another system (test `tadadm_service` "local: ...", failed first). Not built: the
    list's grouping by system (one entry per link here) and the 110006B check.
- Where the receiving SINTRAN puts a message from another system, and how large it makes its buffer:
  this kernel keeps XMCSM as the size. Measured only that TADADM wrote 28 bytes over a 13-byte
  request that came with XMCSM 0400h, which a larger receive buffer would also allow.
- What sets role 40h on TADADM's answers and 54h on its FD message, and frame flags 92h/96h on TAD
  data, is not measured: this side sends those as role 00h / 94h and frame flags 82h. The receiving
  side gives the same message types either way.
  **Read in the carve, 2026-12-08** (NDInsight `tools/sintran-segment-carver/versions/L-VSX-500/re/segments-ref/076-S3XMK/076-S3XMK.asm`,
  segment 076 S3XMK, the XMSG kernel, load base 120000B; read, not run). In XFSND's entry MFSND (125374B), at
  125472B-125514B a word in the kernel's record at B+135B is rebuilt from the word at B+67B (the option bits
  the caller's T carried; that B+67B holds the caller's T is read from the code's use of it, not traced):
  `LDA ,B 135` / `AND 161` (keeps bits 0, 4, 5, 6), then T bit 9 (XFSEC) -> bit 2 (04h), T bit 13 (XFHIP) ->
  bit 4 (10h), T bit 12 (XFBNC) -> bit 3 (08h), and bit 6 of word 1 of the record X points at (B+65B) -> bit 6
  (40h); `STA ,B 135`. Bit numbers read from the instruction words (bits 6-3 of BSET/BSKP), e.g. 174225B =
  BSET ONE bit 2 of A. These three low bits agree with the probe measurements above (XFSEC 04h of 84h, XFHIP
  10h, XFBNC 08h). NOT FOUND in MFSND: anything that sets bit 7 (80h) or ties 40h to XFWTF (bit 15). The
  segment stores to B+135B at 29 places (`STA`/`STT ,B 135`); only MFSND's was followed, and whether B points
  at the same record in all of them was not checked. NOT PROVEN: that the low byte of B+135B is the role byte on the wire (the frame is built in the
  network path, not followed), and where the frame flags (82h/86h/92h/96h) come from. So nothing is built;
  settled by following B+135B from MFSND to the network gateway's frame build, or a lane-2 probe XFSND with
  XFWTF+XFSEC+XFHIP to another system and the frame read.

Measured on lane 2 by nd-lang probe MONYQ (first slice, nd-lang
`docs/measurements/xmsg-remote-hdlc-2026-12-06.md`) and by probes MONYR, MONYS and XMSG-COMMAND's
DEFINE-SYSTEM-ROUTE (second slice, `docs/measurements/xmsg-remote-hdlc-2-2026-12-06.md`, nd-lang
56ced044), SINTRAN III system 100 to a libxmsg capture node as system 901. Built from them:

- XROUT services XSDRN (DEF-REMOTE), XSLKI (START-LINK), XSGIN and XSDAT (DEFINE-FRIEND-SYSTEM), for
  exactly the letters XMSG-COMMAND sent, with the replies byte for byte (`src/support/mon_xrout.c`).
- XSDSY (74, DEFINE-SYSTEM-ROUTE) to the local XROUT: `01 4A 00 08 01 02 <system> 02 02 <via>` for a
  system XSDRN did not name, via a system XSDRN named with its link up, is answered `01 00 00 00` and
  kept (`MonXroutNet.routes`); nothing goes on the line.
- The network table in the kernel (`MonXmsgNetOps`, `mon_xmsg.h`) and the network module
  `src/net/mon_xmsg_net.c` (library `mon_xmsg_net`, built only with libxmsg): one libxmsg node per
  link, bytes in and out through the host (no sockets in ndmonlib).
- The reachability exchange: an idle link sends nothing; the first message for a system makes this side
  send a reachability request itself (Flags1 FFFF) and hold the message until the reply (or the other
  side's own request), then send it at Flags1 0000. The call answers at once (T 1).
- XFSND to a remote magic: frame flags 82h; role 00h for no option, XFTCM (000414B), XFWTF (100014B),
  XFWAK (040014B); 84h XFSEC; 10h XFHIP; 94h XFSEC+XFHIP; 08h XFBNC (010014B); XMCSM = the body
  length; through the door T 1, A 1, D X as loaded. XFFWD alone (004014B): T 177773B (XENIM), A D X as
  loaded, nothing sent.
- XFSND 022014B (XFROU + XFRRO), A another system, D 0: the letter goes straight to that system's XROUT
  (port word 0), 82h/00h, XMCSM the body, source the program's port; T 1, A 1, D X as loaded.
- An XSLET with -2 naming a system XSDRN gave, sent with XFROU alone, is forwarded by XROUT: 86h/E4h,
  destination port word 0, source the program's port, the body unchanged.
- Receive: the role byte decides T: 00h, 84h -> 1 (XMTNO); 10h, 94h -> 3 (XMTHI); E4h, 60h -> 2
  (XMROU). A the hashed sender magic, X the body length also when XMCSM is 0100h or 0400h; XFMST the
  sub-header source.
- Letters from another system to XROUT (port word 0): an XSLET to a name a local port holds (with no -2,
  or with -2 = "D" + this system's number) goes to the holder as XMROU with the remote sender's magic,
  the bytes as sent.
- A secure message refused XEIMA comes back as XMTRE, X 177755B; a non-secure one refused XEIMA is
  dropped and the sender sees nothing.
- Tests: `xmsg_net` (the measured letters, replies, the reachability exchange and sub-headers against a
  bare libxmsg node, and two ndmonlib kernels joined by an in-memory byte pipe); `calling`
  (`test_200B_remote_door`: the door's T A D X per option with a network table that keeps the frame).

Still stopped by name (not measured):

1. XSDSY to a system XSDRN named, via a system with no name or no link, a second route for a system;
   what a route then does for a message to that system (no link to it: stops). Other letter shapes of
   XSDRN, XSLKI, XSGIN, XSDAT; a second START-LINK (what the reply values 2 and 1 mean is not known);
   XSGIN of the name of a named port (the local system name and an unknown name are built, nd-lang probe
   MONZI, 2026-12-09).
2. XFSND 023014B (XFROU + XFRRO + XFSEC) to another system: the probe's XSLET gave role 80h and XMCSM
   the body length, XMSG-COMMAND's XSDSY gave C4h and XMCSM 0100h. The visible differences are the
   service in the letter and that the probe did XFSCM first; which one decides is not measured.
3. XFSND 023014B with A = this system's number (XMSG-COMMAND's local DEFINE-SYSTEM-ROUTE): XROUT's work
   is built, but the guest MON trace shows no return line for the call, so its T A D X are not known.
4. No reachability reply within 5 s; a link not up at all; why the first slice's first boot sent nothing
   and no request.
5. Other XFSND options or pairs (XFFWD with others, XFBNC with others), what XFFWD alone leaves as the
   current message, a second forwarded message, a secure XSLET to another system, an empty message, a
   message longer than one data frame from a buffer larger than the message (stops: a long message's XMCSM
   is the total length in the one capture, sent from a buffer of that length), one longer than two frames.
6. Receiving. BUILT 2026-12-09: a frame for a port that is not open here gets real SINTRAN III's answer,
   a 14-byte subtype-07 error frame, Flags1 the refused frame's own, Flags2 FFEDh (XEIMA, -19), and no
   acknowledgement (NDInsight `SINTRAN/XMSG/DOC/captures/TRIO-SEQUENCE-2026-08-11/FINDINGS.md`, `seq.txt`:
   `100 102 NetErr 0091 FFED` right after 102's `Data 0091`, no Ack between; read in the decoded lists).
   The link's node runs with `reject_closed_ports` on and libxmsg's `port_open` callback (pin 6c47e5a,
   callback from 3fc6ec8) answered by `mon_xmsg_net_port_open` from the kernel's port table; the kernel
   never sees the refused frame and the link goes on. Test `test_xmsg_net` part 6 (failed first, 11
   checks): D100's TADADM FD poll to a dead TAD port (nd-lang `docs/measurements/d100-copy-connect-to-2026-12-09.md`
   fault 2: `00 00 00 02 fd 00`, 82h/54h, 100:0353 -> 19999:0175) sent twice, each answered by exactly
   `21 13 00 07 00 64 4e 1f <Flags1> ff ed <checksum>` and no Ack; the same poll to an open port is
   acknowledged and received T 3. Not measured on lane 2 (no lane-2 capture of a refusal exists). Still
   stops by name: a port
   with its wake-up bit set, an XMTHI message for a port with messages queued (its place), any other
   role byte (08h, 80h, C4h were sent but not received), XMCSM other than the length, 0100h, 0400h.
7. XSGSY (113B) from another system about THIS system is answered (2026-12-09): D100's own answer to the
   same question about itself (RetroIO `ListRoutingTests.cs`, the captured request 102 -> 100 and its response):
   86h/60h, both address fields the asker's, XMCSM the request's, body serial 00 0010, then 1 = the system,
   2 = 4 (local), 3 = the system, 4 = 0 (meanings: COSMOS Programmer Guide XSGSY). A private D100 copy asked
   this while it booted and the link stopped (nd-lang `d100-copy-cosmos-fa-2026-12-09.md` run 0);
   `test_xmsg_net` sends that frame (failed first with the live stop text). XSGSY about any other system stops
   by name ("the first system at or above N" over the routes is not measured, and that path has no test).
   Letters from another system: any other service but XSLET, a name nobody here holds, a connection port, a
   -2 other than this system's name. An XSLET whose parameter block runs past its length field: lane 2
   sent it back to the sender 86h/60h with BOTH address fields the sender's, XMCSM the body length,
   byte 1 = 06 (ND's constants name 6 XRMMP; that this is what lane 2 meant is not measured). Built
   with `xmsg_node_send_commit_forward` (`xmsg_net` part 2, the frame back on 901 as T 2, byte 1 06).
8. A refusal of a forwarded message, and any error code but XEIMA.
9. A full send window (waiting for room is not built).


- `xmsg_subhdr.h` says XMCSM is the class word 0400h on a letter. Lane 2's letters from programs and
  XROUT's forward carried the body length; XMSG-COMMAND's XSDSY letter carried 0100h. The comment
  should say XMCSM is set by the sender, not fixed.
- The node's reachability: lane 2 sends its own request before the first datagram for a peer (second
  slice section 5), not at link-up and not on an idle link. `xmsg_node_resync` does what ndmonlib needs;
  the hdlcgw advice to resync at every link-up does not match lane 2.

Differences with other code (lane 2 decides; for the RetroIO and libxmsg sessions):

- RetroIO `src/RetroIO.Protocols.Xmsg/src/Enums/XmsgOptionConversion.cs` (commit 5ff1679) now has the
  first slice's five role bytes. Not there yet: XFBNC 08h and XFTCM, XFWTF, XFWAK 00h (second slice
  section 6). RetroIO maps a received role byte to send options (secure or not,
  `XmsgKernelServer.cs` line 504); lane 2 gives the receiver a message type by it (E4h and 60h XMROU,
  10h and 94h XMTHI).
- RetroIO's `XmsgKernelServer.cs` was searched for a reachability request before the first datagram
  and none was found (a search, not a read of every path).

## M78 - MON 105B, 124B, 152B of TADADM: 105B and 124B built in the measured forms, 152B not (open, 2026-12-06)

TADADM (an RT program) calls 105B, 124B and 152B. nd-lang probe MONYK, run as an RT program on lane 2
(docs/measurements/rt-152b-124b-105b-lane2-2026-12-06.md there), with TADADM's lists read from the
NDInsight carve 036-S3TAD (124B A 110631B = device 601B, IOFlag 0, RT program 0; 105B A 110634B =
one address; 152B A 116050B = one address).

Built 2026-12-06 (ND-100 calling forms in the YAML, both copies; test_calling test_105B_124B):

- 124B from a background program (not an RT program), device 601B input part, RT program 0 (nd-lang probe MPAQ on
  lane 2, round 24, 2026-12-13): the program ends with ERROR 00 AT n; ILLEGAL MONITOR CALL and 124, n the address
  after the MON (mon_nd100_illegal_monitor_call); built. Other parameters from a background program stop by name.

- 105B from a background program (not an RT program) of user SYSTEM, RTProgram 0 (nd-lang probe RTSA on lane 2,
  docs/measurements/core-round32-2026-12-14.md there, 2026-12-14; the call UE-PSERVER-C03 makes at 146251B): the
  program ends with ERROR 00 AT n; ILLEGAL MONITOR CALL and 105 (mon_nd100_illegal_monitor_call); built. An RT
  description address from a background program, or another user, stops by name.
  Why it is illegal there (lane 2 traced with the debugger, 2026-12-22, and the L07 carve NDInsight
  versions/L-VSX-500/re/segments-ref/017-S3SMPIT, label BMCAL at 032247B): the MON dispatch jumps to BMCAL, which loads
  X from RTREF (004007B, the caller's RT description), takes word 17B (ACTPRI, the program's PCR word) and tests it
  with BSKP ONE 10 DA. A BOP bit number is written times 8 (ND-06.014.2A section 3.2.2.6: "bits are number 0, 10, 20
  ... because <bn> is contained in bits 3-6"), so this is bit 1, and bits 0-1 of the PCR are the ring number (section
  2.3.8.2). With bit 1 clear (ring 0 or 1) it goes to ILMER (032214B), ILLEGAL MONITOR CALL. RTSA's word was 004214B,
  ring 0. The ring reading is NOT the rule, measured: an RT program in ring 0 may give 105B. nd-lang run RTY5
  (tools/image/lane2-commands/RTY5.cmds, lane 2, 2026-12-22, as RTY3 but MONYK on NEW-SEGMENT 142,0 and RING 0 in
  CHANGE-RT-DESCRIPTION; LIST-RT-DESCRIPTION MONYK then showed RING 0): 105B of the passive REGSA came back P+1 with
  A 000445B and 105B of itself ended the program, the same as RTY3 in ring 2. So what makes 105B illegal for a
  background program is not its ring; it is not known yet which word the BMCAL test reads for an RT program, or
  whether an RT program reaches 105B by another path. ndmonlib's rule (background program: illegal; RT program:
  the measured cases) matches every run so far.
  Built 2026-12-27 (MON lane high's probes MRGB and MRGC, boots 418 and 419, rows MHR20B/C, base8, SYSTEM): 100B with
  RTProgram 1 and 124B on device 1 output part, RT program 0, from a background program each printed ERROR 00 AT 5;
  ILLEGAL MONITOR CALL and the number. So for a background program 100B and 124B are refused whatever the
  parameters (test_calling, 3 checks failed before). Also seen in RTY5, not followed up: the 124B cases I and K gave A
  177777B where RTY3 gave 0.
  Where an RT program's ring comes from when none is given, measured: nd-lang run RNG0
  (tools/image/lane2-commands/RNG0.cmds, lane 2, 2026-12-22) RT-loaded REGSA on NEW-SEGMENT 143,,,, (the segment
  ring left empty) and left the RING answer of CHANGE-RT-DESCRIPTION empty; LIST-RT-DESCRIPTION REGSA showed RING 0,
  initial and actual. That is the manual's default (Real Time Guide ND-60.133.02A section 3.6.2: NEW-SEGMENT's ring,
  default 0), so an RT program loaded with no ring answers is in ring 0 on SINTRAN III too.

- 124B from an RT program, device 601B input part, free: RT program 0 reserves it for the caller,
  A 0, P+1; RT program = a passive RT program's description address reserves it for that program
  (ReservationEntry.input_rt, mon_reserve_device_for_rt), A 0, P+1.
- 105B from an RT program: of a passive program P+1, A as loaded; of its own address the program
  ends at once (mon_end_program, as 0B).
- 123B after 124B (MONYK J and L): the release of a part the caller holds A 0, the part free; the
  release of a part another program holds (here REGSA, by 124B) A 177777B, the part stays reserved.
  Both P+1 (YAML 123B result Status in A, both copies; test_calling test_105B_124B).

Not measured, so stopped by name:

- 152B: P+1, A and D set, T 0, the same for 0 and the own RT description address; a second list
  address is not written. How A D code the name is not known (MONYK 006474B 163113B, REGSA
  011024B 072301B), so 152B is not built (no ND-100 calling form: mon_nd100_no_form).
- 124B: a part already reserved, another device or the output part, RT program = the caller's own
  address or a running program, a caller that is not an RT program, any ND-500 call; and an RT
  program word that is no RT description address (lane 2: console error `Illegal RT-program
  address`, the program ended; the console text around it was not kept).
- 105B: RT program 0, a running program other than the caller, an address that is no RT
  description, a caller that is not an RT program, any ND-500 call.
- 140B of a part 124B reserved for another RT program (it would name that program; not measured).
- 123B: what A holds after the release of a part nobody holds is not measured (DEV1B did not see
  A); it is given back as loaded, P+1. A bad device number or IOFlag stops by name.
- The values TADADM's lists hold at run time (105B's word 110410B).
- Where SINTRAN's 105B goes after CALLP (lane B, nd100x debugger on lane 2, 2026-12-22, nd-lang
  ue-installer-commands-lane2-2026-12-21.md sections 5.21, 5.22). Proved by single steps at level 2, PCR 051606B
  (PT 10), on a CALLP pass that was not 105B: MFELL 072114B sets level 2's P to 032201B (CALLP) and starts level 2;
  032201B is reached by every call that goes through MFELL, so a break there cannot pick out 105B; at 032212B
  LDT I ,X 70 loads T from the request X points at, and 032213B (RADD CLD ST DP) jumps to T. So the step from
  032213B to 032247B that 5.22 saw for 105B is this jump with T = 032247B. It is not a fixed side path. Not
  proved: why T was 032247B and not the worker 036721B (MCTAB[105B]) in 5.22. With breakpoints at 032247B and
  036721B only, a rerun of probe MSR1 (105B on BOPCOM) hit neither at level 2. 036721B was hit at level 1,
  PCR 021606B, page table 4: another address space, not shown to be the worker. Still open.

Measured 2026-12-13 (nd-lang probes MOZA, MOZB, MOZE, round19-lane2-2026-12-13.md section 1): 105B from a
background program, with RT program 0 or with its own RT address (MON 30B gave 023337B), never came back; SINTRAN
III then made 122B, 122B and 123B itself and no @ came for 60 s, until ESCAPE. What the program is waiting for was
not read in the carve. 105B from a program that is not an RT program still stops by name.

## M77 - XMSG functions of TADADM and CONNECT-TO: cases not measured (open, 2026-12-06)

nd-lang probe MONYG on lane 2 (docs/measurements/xmsg-tadadm-functions-2026-12-06.md there; a
background program of user SYSTEM) measured XFPRV, XFWHD, XFPST, XFRRH, XFALM, XFSND 121014B and
003014B; built that way (test_calling, test_200B_tadadm). XROUT XSGNI (105B) is built from the
LIST-NAMES capture (NDInsight SINTRAN/XMSG/DOC/XMSG-PROTOCOL.md 9.1.2) and the lane-2 answer for
LANE2. Not measured, so stopped by name:

- XFPRV from a background program of a user other than SYSTEM.
- XFPST with XFWTF.
- XFSND 121014B (XFSEC+XFHIP+XFWTF) to the magic number of a closed port.
- XFALM with XFEXC, of another size than the task's allocated one, or with too few free messages
  (the guide gives no error code); XFWHD with no current message.
- XSGNI over the local system row when the host has given no XMSG system name
  (mon_xmsg_system_set_name), and with a 16-bit parameter 1 that is not 0.

Measured 2026-12-06 (nd-lang probes MONYH, MONYI, MONYJ, each run as an RT program of SYSTEM,
docs/measurements/xmsg-rt-xfprv-xfwak-2026-12-06.md there) and built (test_calling,
test_200B_tadadm_rt): XFPRV from an RT program (T 1, A D X as loaded), XFPST+XFWAK (as XFPST, no
wake-up bit), XFRRH+XFWAK (as XFRRH, the wake-up bit set on an empty port).

Measured and built 2026-12-06: a message sent to a port whose wake-up bit an RT program set
(XFRRH+XFWAK, MONYJ; XFRCV+XFWAK sets the same bit) makes SINTRAN start that RT program again: the
program, running when its own message arrived, was started again after each MON 0 until ABORT, its
memory as the run left it (the letters went on), and LIST-RT-DESCRIPTION showed it ACTIVE with
REPEAT. ndmonlib: XFSND to such a port sets MonRtProgram.repeat and calls MonRtHost.woken
(mon_rt_woken; test_calling test_200B_tadadm_rt); the host starts the program again after its end
(sintranx subsys/nd100). Not measured, so stopped by name (the sending call): the same for an RT
program that is not running when the message arrives, a host with no wake-up hook, and a message
that reaches such a port as a returned secure message or through XROUT.

Measured and built 2026-12-06 (nd-lang probes MONYL, MONYM, MONYO, MONYP, background programs of
SYSTEM, and MONYN, an RT program, run RTY4; docs/measurements/xmsg-background-wake-2026-12-06.md
there; test_calling test_200B_background_wake, test_rt_run_end_xmsg):

- The wake-up of a background program (CONNECT-TO is one): XFRCV, XFRRH or XFPST with XFWAK on an
  empty port sets the wake-up bit (XFPST+XFWAK too: MONYL X to \; in MONYI the XFRRH with no option
  after it cleared it). A message to the port clears the bit and sets the program's restart flag
  (MonSystem.background_restart); its next 104B comes back at once, P+1, and clears the flag (0
  basic time units of 250). One wake-up for each setting of the bit (MONYM K; MONYP b, c). The
  program is not started again after its MON 0 (MONYO).
- Calls with no option on the empty port: XFRCV leaves a bit XFRRH+XFWAK set (MONYP D); XFRRH clears
  one XFRCV+XFWAK or XFPST+XFWAK set (MONYP L, MONYM Q); XFPST clears one XFPST+XFWAK set (MONYP T).
- The end of an RT program's run closes its ports (mon_rt_run_ended, also from mon_rt_ended): its
  second start's XFSND from the port the first start opened gave T 177752B (XEIPN), A D X as loaded,
  and no third start came (MONYN). So the wake-up bit does not outlive the run; the host calls
  mon_rt_run_ended before a REPEAT start.

Not measured, so stopped by name: any other no-option pair on an armed empty port (XFPST after
XFRRH/XFRCV+XFWAK, XFRCV after XFRCV/XFPST+XFWAK, XFRRH after XFRRH+XFWAK), and XFWTF on an armed
port; a 104B of a later program when a program ended with the flag set; a returned or routed
message to a background program's woken port. Not measured and NOT stopped (no MON call to stop
at): what the restart flag does to any call but 104B (XFRCV with XFWTF, 135B, terminal input
waits); a message to an RT program's woken port when the bit is cleared (here it stays until the
run ends).

Not measured and NOT stopped (no MON call to stop at): what the end of a task does with its
allocated messages. Built: those on its AAML are freed, one another task holds becomes a normal
message (mon_xmsg_task_end).

## M75 - Device 1 and 0 in an RT program: two cases not measured (open, 2026-12-06)

An RT program's session (MonSession.rt_program, set by the host that runs it) has no terminal of its
own. nd-lang probes DEV1A and DEV1B on lane 2 (docs/measurements/rt-loading-lane2-2026-12-05.md
section 4, run 3, the console logged in as SYSTEM) gave: OUTBT (2B) to device 1 writes on the
console, skip return, A kept; INBT (1B) from device 1 error 5; RESRV (122B) of device 1, both parts,
-1; RELES (123B) of device 1, both parts, back at P+1. Built that way (test sessions, rt_programs).
Not measured, so stopped by name: 122B and 2B of device 1 from an RT program with nobody logged in on
the console (does 122B then give 0, does OUTBT still write, does INBT still give 5?); 122B and 2B of
device 2 from an RT program; INBT of device 0 from an RT program (an RT program has no command line).
A probe run with the console logged out would settle the first.

## M74 - RT, ABORT, LIST-RT-DESCRIPTION: what a running RT program shows is not built (open, 2026-12-06)

nd-lang docs/measurements/rt-commands-lane2-2026-12-06.md (runs RTL3 and RTL4) and
rt-start-lane2-2026-12-06.md (run RTL6, the carve of RTENT 011647B). Built: an unknown name gives CR LF
"ILLEGAL PARAMETER" CR LF CR LF for all three; LIST-RT-DESCRIPTION of a program never started prints
the PASSIVE screen; RT hands a loaded program to the host (MonRtHost, mon_rt.h) with ACTUAL := INITIAL
and P := START ADDRESS, the other registers as the last run left them (mon_rt_ended), and prints CR LF;
ABORT of a running program asks the host to end it and prints CR LF (test rt_loader). Not built, so
stopped by name: LIST-RT-DESCRIPTION of a program RT has started. Built 2026-12-26 (MON lane high, lane 2 boot 191,
row LRTD1, ~/mlow-keep/b191-session.log offsets 14124 to 15191; test rt_loader, 5 checks failed first): with no name
it asks "RT-PROGRAM (NAME OR ADDRESS (OCT)): " and the name typed there is taken as a typed name; the start of a
name (XMF of XMFIDO) gives CR LF "ILLEGAL PARAMETER" CR LF CR LF as an unknown name does; a second parameter
(XMFIDO,X) is passed over. An empty answer and an octal address still stop by name (not measured). The started
screens of boot 191 (XMFIDO, BCH01, DUMMY, BAK01, TIMRT, NKSERV: IN TIME QUEUE, the wait words, BACKGROUND PROGRAM,
TIMESLICED, CLASS, LAST STARTED, RESERVED/DATAFIELDS) show live state of SINTRAN's own programs that ndmonlib
does not keep. Run RTL6 gave the form after the end
(`START ADDRESS:      0B   LAST STARTED:     3 SECS`, ACTUAL = INITIAL, the registers left at the MON 0
with P after it), but LAST STARTED was seen only as 1 and 3 SECS and 22 BASIC TIME UNITS: when SINTRAN
III changes from units to seconds, and to what for long times, is not measured; a running program's
wait-state words, IN TIME QUEUE and RESERVED/DATAFIELDS lines depend on what it waits for. Also
stopped: RT of a program that runs, with a segment two, NPIT other than APIT, a ring other than 2;
ABORT of a passive program; no name, more than one parameter, a name that is only the start of a known one.

## M73 - RT LOADER LOAD: the cases run RTL2 did not reach stop by name (open, 2026-12-06)

nd-lang docs/measurements/rt-brf-load-lane2-2026-12-06.md (run RTL2, lane 2): CHATSV, CHATLIB,
XMP-100-1-B02, MON-CALL-1B-A00 and PLANC-1BANK-I01 loaded onto a new segment give, in mon_rt_brf.c,
the same 24644 words as lane 2's OCTAL-DUMP and the same 124 symbols in the same order as its
WRITE-SYMBOLS (test rt_brf_real; the files are not in the repository, NDMON_RT_BRF_DIR names them).
Not reached by that run, so they stop the loader by name: LOAD with a link segment or with no load
segment; a file that is not found (the loader's answer); a MAIN whose RT program is there already
(the manual's REPLACING? question); an AFR onto a reference whose symbol is not yet defined (the
BRF-LINKER keeps such references in the loaded words, the RT loader in its linking table,
ND-60.072.02 2.1.3, so the two may differ); a REF to an RT program name (the manual gives it the RT
description address); a symbol defined twice; a bad checksum (the message); the groups LC, ASF, ADS,
the two-bank groups and every group not in the five files, in a loaded unit; WRITE-REFERENCES with
undefined symbols (their line form) or to a file; WRITE-LOAD-ADDRESS with no segment; WRITE-SYMBOLS
and OCTAL-DUMP (run but written to files, their terminal form not kept). What the RT loader puts in a
reference word before its symbol is defined is not shown (no such word was left in the run's dump);
ndmonlib puts 0. Linking to another segment (the RTFIL table, ND-60.072.02 2.3) is not built.

## M72 - RT LOADER: what is read from one case, and what stops (open, 2026-12-06)

nd-lang docs/measurements/rt-loader-dialogue-2026-12-06.md (run 4, lane 2). Rules mon_rt_loader.c
takes from single cases, so not proven general: a NEW-SEGMENT number with an 8 or 9 in it gets
the lowest free number and "NEW SEGMENT NO:" (2529 only; 132, 150, 2530 were silent), and that text
then stands for the segment in LOAD, at SEGMENT ONE, and (not made yet) RELEASE-SEGMENT; RELEASE-SEGMENT
of such a text no segment has gives SEGMENT NAME NOT DEFINED (run RTL3, 2529 only); the third
NEW-SEGMENT of a load operation gives THIS COMMAND IS NOT ALLOWED NOW (one case, "NEW-SEGMENT,2,,,").
Stops by name, not measured: the LOAD cases of M73, a shortened loader command with a hyphen where matching it as one start and part by part differ (run RTL5 measured only starts without a hyphen and WRITE-L), YES with text after it,
NEW-SEGMENT with no number or with type/protection/WP-NP, DECLARE-PROGRAM with an address,
CHANGE-RT-DESCRIPTION of a missing program or inside a load operation (the texts NO SUCH
RT-PROGRAM NAME and THIS COMMAND IS NOT ALLOWED NOW were seen in runs 1-2 but their framing was not
kept), RELEASE-SEGMENT of a used segment, END-LOAD with no load operation, WRITE-PROGRAMS to a file,
HELP and every other loader command. WRITE-PROGRAMS on lane 2 also lists SINTRAN III's own RT
programs (DUMMY, XROUT, BAK01, ...) in an order not known; ndmonlib lists only its own, in place
order. Why segment 150B (made by NEW-SEGMENT, nothing loaded) was PARAMETER NO.  3 IS ILLEGAL for
CHANGE-RT-DESCRIPTION is not known; ndmonlib refuses a segment with nothing loaded the same way.

## M71 - RT LOADER NEW-SEGMENT: what its first parameter does is not measured (open, 2026-12-06)

The RT LOADER (nd-lang docs/measurements/rt-loading-lane2-2026-12-05.md): what NEW-SEGMENT does with its first
parameter was not measured (2529 gave segment 132B; 132 gave no answer line and 132B was used), so the dialogue that
sets it stops by name until it is. (That the RT descriptions and the loader's segments are there after a new start
is measured and built: nd-lang docs/measurements/rt-loader-files-2026-12-18.md, mon_rt_store_save, test
test_rt_loader kept_between_starts.)

## M70 - XROUT after a named port closed while its letter was still held: out of order (open, 2026-12-05)

nd-lang probe MONXT on lane 2, two runs on two boots: port P1 named XECHO received an XSLET
delivered to it by name (element 161616B) and the program kept it (never released); P1 was then
closed. The next secure XSLET to XECHO (sent in 161621B) came back XRUNN, but in element 161616B,
the letter still held; the XSNAM after it (sent in 161624B) was answered by an 18-byte XMROU
message in 161621B with the returned XSLET's bytes, where a 4-byte XSNAM answer was due. When the
program that held such a letter ENDED instead (MONXV after MONXT), the next answers came in order,
in the elements sent. Why the elements move is not known (XROUT may keep a reference to the
letter it delivered). ndmonlib stops every XROUT letter by name once such a close has happened
(mon_xmsg_route_out_of_order). A program that releases the letter before closing its port is not
affected.

## M69 - XFREA through 513B: what made a 12-byte message read 0 bytes in G513C (open, 2026-12-05)

nd-lang probe G513C on lane 2: after 12 bytes were written, the calls XFREA 20 at 0 (12 bytes),
XFWRI 8 at 196 (XEILM), XFREA 8 at 196 (0 bytes), XFWRI 8 at 200 (XEIDP), XFREA 0 at 0, XFWRI of
4001B bytes (XEITL) left a message that then read 0 bytes at 0, and XFMST gave length 0. Probe
G513D showed that none of the three refused writes alone does it (each followed by a read of 12).
What is left is a read past the length (XFREA at 196) or a read of 0 bytes; which one, if either,
and how, is not measured. ndmonlib keeps the length: a program that reads past the end and then
reads from the start gets the bytes back here and none on lane 2. Also not measured: an XFWRI
with a displacement beyond the buffer or an odd one that would pass its end (stopped by name),
and the ND-100 registers after XEILM and XEIDP (stopped by name on the ND-100).

## M68 - 267B TimeOut with No Wait on: what is left after the early end (open, 2026-12-05)

SINTRAN III (nd-lang probe MONTO on lane 2, ND-100 program, 307B TerminalNoWait on for the input
of device 1): when a 1B of device 1 has found no byte under No Wait before the 267B, the 267B
comes back at the first byte typed, with RestartReason 1 (break restarted) in A, after 243B units
of a (764B,1) wait; with nothing typed it runs its time, A 0. With No Wait on and no such 1B, the
same call ran its whole time although a line was typed. Built: MonSession.tmout_arm, set by that
1B, and the 104B wait made in slices that end early at a byte waiting (mon_clock_hold_call_until).
ESCAPE typed during such an armed wait: measured on lane 2, boot 269 (new-planc row MHR21, MONTO case 5,
(764B,1)): the program ends with "USER BREAK AT 44B", the word after the MON, and @, as in the unarmed wait
(M2TU). Built: it takes the same user-break path (2026-12-27).
Not measured, and stopped by name: a 267B after the miss when a byte read or an earlier 267B came
between; such a 267B with bytes already waiting at its start; 104B after the miss (does a typed
byte end it?). Also not known: whether a break character is needed when the terminal's break
table is not the default, 135B WaitForRestart in the same state, and RestartReason -1.

A 267B after an earlier 267B that ran its time, with no new miss between: measured on lane 2 (nd-lang probe
MONZN, MON lane low's boot 162, 2026-12-26; sintranx BUGS S130): (2,1) ran its time, A 0; then (764B,1) came back
when X was typed, after 536B units, A 1. Built (test_mon_handlers.c, MONZN 2, failed first on the stop): a 267B that
runs its time leaves the early end armed. Still stopped by name: a 267B after one that ended at a typed byte, with no
byte read between.

nd-lang probe MONZB on lane 2 (2026-12-07): after that early end and the typed bytes read with 1B, a 267B
(764B,1) ran its whole time with A 0 though a line was typed during it, and a (62B,1) at once after it, with
those bytes waiting, ran its time too. Built (`test_mon_handlers`, 1 check failed first):
MonSession.tmout_arm 3 (the early end) and 4 (a byte read after it); in 4 the call waits its whole time.
COS-CONN-TO-E02's main loop makes that call after the log-in name.

nd-lang probe M2TU on lane 2 (2026-12-22), the forms the programs use (VISI-SERVER-A05 (77777B,4), WP-PRINT-N09 and
others (0,1)): (0,1) back at P+1 with A 0 after 1 unit, (1,3) after 5670B units (one minute), (77777B,4) not back
after 90 s. ndmonlib gave the same (`test_mon_handlers`, passed with the code as it was). Not measured: that unit 4 is
an hour (the manual's word). Still open: a 267B right after the early
end with no byte read, a byte read after the miss with no 267B between, and a 267B after an armed one that
ran its time.
The ND-100 worker carved, 2026-12-24 (MON lane high). MCTAB[267B] (044-S3IDPIT 005620B + 267B) = 040713B; MPPTA
gives page table 10, so the image is 025-S3IRPIT (NDInsight .../L-VSX-500/re/segments-ref/025-S3IRPIT). The names are
from SYMBOLS/L07/SYMBOL-1-LIST: TMOUT=040713, GET2=000370, CLCON=041235, ATIME=004136, RTREF=004007, FTIMQ=011144,
TTIMQ=011100, RETRT=010323, DTIME=4, ZAREG=12B, 5TMOU=12B, 5REP=16B.
- 040713-040716: GET2 fetches the two parameters (,B 20 the count, ,B 21 the unit), and CLCON turns them into basic
  time units.
- 040717-040723: adds ATIME and stores the end time in the RT description's DTIME (RTREF ,X 4).
- 040724: FTIMQ takes the program out of the time queue.
- 040725-040730: in STATUS (,X 1), clears bit 13B and sets 5TMOU (bit 12B). 5REP is left as it is.
- 040731: if 5REP (bit 16B) is set, it puts A = -1 into the saved A (ZAREG, ,B 12) and goes to RETRT at once, with
  no wait. Otherwise TTIMQ puts the program into the time queue, and then RETRT.
So RestartReason -1 is "5REP was already set when 267B started": the call does not wait. 5REP is SINTRAN's repeat
bit, which a driver sets when it wants to restart a program that is not waiting yet (MP-P2-TERM-DRIV.NPL 060133B,
"TO AVOID TIMING HOLE"). It is cleared where a program is started again (MP-P2-1.NPL 051110B, BZERO 5WAIT BZERO
5REP). The ND-500 form, M5TMOUT (MP-P2-N500.NPL 140363B), does the same with 55REP, and clears it.
Not read: which terminal-input path sets 5REP for a 1B that found no byte under No Wait (MonSession.tmout_arm in
ndmonlib), and what bit 13B of STATUS is. Not built: the carve does not answer the open cases above until that
path is read, so nothing changes in the handler.
Read further, 2026-12-24 (MON lane high):
- Bit 13B of STATUS is 5ABS (SYMBOL-1-LIST: 5ABS=13B), the "absolute time" flag, so TMOUT makes the wait relative to
  now. NDInsight SINTRAN/OS/02-QUEUE-STRUCTURES-DETAILED.md agrees in decimal (bit 11). Other names also have the value
  13B (5PGU, 5MQCU and more), but they belong to other words; this one is from the RT description's STATUS.
- In the NPL sources, 5REP is set on an ND-100 program in one place only: MP-P2-TERM-DRIV.NPL 060133B (CHPAIRFREE, the
  output ring buffer of a terminal pair). RP-P2-TAD.NPL 116762B only tests it, and the other places (CC-P2-N500,
  RP-P2-N500, MP-P2-N500) set 55REP, the ND-500 bit. So the terminal INPUT path does not set 5REP. A 1B that finds no
  byte under No Wait therefore does not give RestartReason -1, which agrees with lane 2's 1 (MONTO).
- A byte typed in No Wait mode (MP-P2-TERM-DRIV.NPL 055037B) goes into the buffer and then to BFULL, which restarts the
  program with "IORESTART" through CXRTACT (055147B). Not read: how the restarted 267B comes back with A = 1, because
  RTACT is resident code (013552B) and no source for it is in the NPL folder. Also not read: in an ND-100-only system,
  which of the two BFULL branches (the 8N500 one with PNW5ST, or BYP1) is in the L07 bytes.
These open cases go to a lane-2 run (boot 4): MONTO again, with a write watch on the probe's RT description word 1
(STATUS) and its saved A (ZAREG), logging P and the new value for each write.
Open, 2026-12-26 (MON lane high): ESCAPE typed during an armed 267B (307B No Wait on, after a 1B miss) is not
measured. Until then it stops by name (test_mon_handlers, MONTO block, failed first: before, ndmonlib ended the
program with USER BREAK there). The unarmed wait keeps USER BREAK (measured, M2TU and VISI-SERVER-A05). The user-break
check sits at the top of mon_267B_TimeOut.c. It is 267B's own check, not one every call runs (the same block is copied in mon_104B_SuspendProgram.c,
and mon_1B_InByte.c and mon_call_line.c have their own; mon_console_poll_user_break is only the shared helper). M2TU
and VISI-SERVER-A05 were not armed, so they do not answer it. Lane 2 may end the wait as for a typed byte (A 1)
instead. Not merged yet: the user-break block is copied in 104B and 267B, and joining them waits until MHR21 settles
the armed case. The row: new-planc tools/image/lane2-commands/MHR21.cmds (MONTO with
ESCAPE in place of the typed line). Carve: new-planc docs/measurements/user-break-address-carve-2026-12-26.md.

## M67 - 343B CONFG on the ND-100: writes, live counts and array elements open (open, 2026-12-05, 2026-12-11)

Built from the NPL source (RP-P2-CONFG.NPL, MNCFG) and nd-lang probes on lane 2: MONIE (nd-lang
`docs/measurements/moncall-336b-nd100-2026-12-05.md`) and MONMA, MONMB, MONMD (nd-lang `docs/measurements/moncall-151b-122b-343b-nd100-2026-12-11.md`).
`mon_work_343B_Configuration` follows MNCFG's order: an index of 56B or more 3201B; function 0, above 6 or one
the index does not allow (FUNARR CFFUN, `confg_legal`) 201B; a user other than SYSTEM in a background program
25B, but function 2 of 51B (the one user function); then functions 1, 2, 4 and 5 from the values the lane-2
SINTRAN gave user SYSTEM. The plain entries do not read the subindex; the descriptor entries 42B, 46B, 47B,
52B-55B give the element of the subindex (3201B for 0 and above the element count). Function 3: a value above
the maximum (WRGENER or CFVAL) 174B, a descriptor with subindex 0 3201B. Function 6 of 42B and 47B with
subindex 0 3201B. Function 2 of 22B (TERCNT) is the terminals of the system list without the TADs; function 2
of 7B (MXTBPROGS) is computed from index 6 as the system start does (PH-P2-OPPSTART.NPL); 30B (VOPFI) is fixed
at generation and taken from the table.

Open, each stops by name:
- function 3 with a value that would be written, and 15B (on/off, which lane 2 wrote): no save area is kept here;
  a descriptor element written (DEWRITE);
- (built 2026-12-11) function 6 of 47B (LINE-PRINTER TYPE, DELOGNO over LPDESC): nd-lang probe MONMW as SYSTEM
  gave 5 for subindex 1, 15B for 2, 3201B for 3 (test_calling: 3 checks failed before). Function 6 of 42B
  (DELOGNO over HDDESC) is built since 2026-12-11 from nd-lang probes MONMT and MONMU on lane 2 (nd-lang
  `docs/measurements/moncall-343b-f6-hdlc-nd100-2026-12-11.md`): as SYSTEM the skip return with the logical
  device number of the element (1360B-1372B for subindexes 1-6, 700B-712B for 7-14B), A D T X as loaded, 15B
  3201B; user RT 25B for subindexes 1-15B. test_calling test_343B_nd100_f6_hdlc: 13 checks failed before;
- function 5 of 20B (RTFREE, free user RT programs) and 21B (SGFREE, free user segments): counts from SINTRAN's
  tables that ndmonlib has no model of (lane 2 gave 222B and 1623B as SYSTEM, 2026-12-11);
- the array entries 36B, 37B, 41B with a subindex other than 0: function 2 of 36B subindex 1 wrote more than the
  value word into the probe, and 41B subindex 12B did not come back to the probe's next line;
- a user other than SYSTEM in an RT program (MNCFG checks the user only for background programs).
The value of 40B (ND110 MICROPROGRAM) was 0 on 2026-12-05 (MONIE) and 100014B on 2026-12-11 (MONMB, MONMD);
the table has 100014B. What changed on lane 2 between the two runs was not looked into. The table is the
lane-2 system's generation; ndmonlib has no generation of its own.
Built 2026-12-11 (nd-lang probe MONMV on lane 2): the subindexes above 13B of 42B, 46B and 53B - 42B ends at 14B,
46B at 20B, 53B at 30B, 3201B above (test_calling test_343B_nd100_subindex: 8 checks failed before).

## M66 - 336B IOMTY on the ND-100: only functions 301B and 303B are carried out (open, 2026-12-05)

The ND-100 form was measured on lane 2 with nd-lang probes MONIB, MONIC and MONID (nd-lang
`docs/measurements/moncall-336b-nd100-2026-12-05.md`): A the address of a list of the addresses of
the function code, the array length and the array; D T X not read. `mon_work_336B_Terminal` carries
out 301B and 303B (get SCSI device definition) with the definitions of the lane-2 pack, a fixed
table: functions 300B and 302B, which would change it, stop by name. Length 0 gives 354B, a device
outside the manual's list 174B (measured for 7, 2200B-2205B, 2226B-2231B, 2236B and 2237B; any other
such device stops by name), except 2206B and 2207B, also outside the list, which are devices of the pack
(1 0 0; probe MONNA, 2026-12-11: the call the four S3-CONFIG programs make),
function 77B 201B. Functions 100B and 2B (probe MONNB, 2026-12-11; the calls of OWS-MAIN-A01 and
TCPIP-MONITOR): the skip return keeps A (the list's address), not 0. 100B of 106B on devices 0 and 1
returns 2, then 1 1 for memory, image and save (7-bit, even parity); length 5 354B, of function 3 201B,
on device 7 240B. 2B device 0 mode 0 is carried out (array kept). Still stopped by name: 100B of 101B,
102B, 107B (measured: 0; 33B 0; 0 0, but ndmonlib keeps no such terminal words, sintranx PLAN C9), 100B
on an 8-bit line or with another length; 2B mode 1 (upper case on device-0 reads, not built), and 2B on
device 1 or 7 or with mode 2 (all accepted on lane 2, the effect not measured). Every other function from
an ND-100 program stops by name until it is measured.
Not known: whether 303B ("current", SINTRAN memory) differs from 301B (image) after a 300B; what
"logical unit number generated" (word 2) is for a device that has no definition.

## M65 - XMSG XFRCV of an empty port gave A 0; lane 2 leaves A as loaded (fixed 2026-12-05)

On lane 2 XFRCV on an empty port gives T 0, A D X as loaded, with no option or with XFWAK: nd-lang
probes MONXL (C: a fresh port, I: after a receive, J: a port that has sent), MONXK G, MONXM G and
MONXN (C, D, F: XFWAK) (nd-lang `docs/measurements/xmsg-second-port-2026-12-05.md`). The A 0 of MONXE G,
MONXF and MONXG was the probes' own fault: their cell P1 lay out of reach of some loads, so those
receives were made with A 0 (port 0); MONXM is MONXE with only P1 moved and gives A 7 where MONXE gave
0. ndmonlib gave A 0; it leaves A as loaded since 2026-12-05 (test_calling: 2 checks failed before).

## M64 - Named segments: which segment number LOAD-REENTRANT-SEGMENT takes (open, 2026-12-04)

On lane 2 (SINTRAN III VSX/500 L on nd100x, nd-lang docs/measurements/reentrant-segments-2026-12-04.md)
RT-LOADER LIST-FREE-SEGMENTS listed 32B, 33B, 34B, 132B, 133B, 134B, ... as free; then
LOAD-REENTRANT-SEGMENT DS1D, DS2D and DUMP-PROGRAM-REENTRANT NOTIS-DS ... DSD took 132B, 133B and 134B,
not 32B to 34B. Why 32B to 34B were passed over is not known (ndtool --segments shows 032 as S3RTACC,
a segment in memory). ndmonlib has no free list of a real segment file: it takes the lowest number not
in its table from `first_free` in SEGMENTS.JSON on, 132B when the file gives none
(MON_SEGMENT_FIRST_FREE_DEFAULT), which is the lane-2 pack's answer and not a rule. Settled by: the
RT LOADER's choice read from the S3RTL carve, or measured on a pack whose free list is different.

## M63 - Named segments: what is there and what is not (open, 2026-12-04)

Fixed: 322B on the ND-100 finds a name a segment has (the skip return, A the number, D T X as loaded;
probes MONSG2 and MONSG3 on lane 2) and gives P+1, A 177777B for a name no segment has (probe
MONSG). The names are matched exactly ('ds1d' and 'S3CP ' found nothing). As SYSTEM,
LOAD-REENTRANT-SEGMENT <file> <segment>, DUMP-PROGRAM-REENTRANT <subsystem> <file> <segment> and
LIST-REENTRANT work as measured (mon_segments.h, SEGMENTS.JSON in the SINTRAN root, so the names are
there after a new start as on lane 2). Tests: test_command_line segments (15 checks failed before),
test_calling test_322B (1 failed before).

Open, each stops by name:
- what a segment holds: the pages of the :PROG file are not loaded anywhere, so a program that uses
  the number (212B ReentrantSegment, 341B SegmentFunction, 337B ChangeSegment and others) cannot run
  that segment's code yet;
- @DELETE-REENTRANT, the RT LOADER and its CLEAR-SEGMENT, DELETE-SEGMENT-NAME, LIST-FREE-SEGMENTS,
  NEW-SEGMENT, READ-PROGFILE, READ-BINARY (the installer's DS-LOAD mode file uses them);
- DUMP-REENTRANT from a :BPUN is built (2026-12-13, nd-lang docs/measurements/dump-reentrant-bpun-lane2-2026-12-13.md:
  the block's pages through the loader's buffer, no name when none is typed, -1 kept as 177777B; test command_line
  dump_reentrant_bpun, 20 checks failed before). Still stopped by name: its questions (lane 2 asked START ADDRESS
  (OCT):, RESTART ADDRESS (OCT): and FILE NAME:), starting a subsystem listed with start -1 (the DR3 run did not
  tell the file's start from the segment's first word), a segment or subsystem name already there, another user;
- the forms not measured: another user than SYSTEM gets PROTECTED COMMAND from the command class
  (M61) at the prompt; a missing parameter, a file that is not there, a segment name already given,
  LIST-REENTRANT with a name more than one ND-500 standard domain fits, or a domain and a subsystem (a name
  several subsystems fit lists them all, an exact name included: MON lane low boot 524, row MLB-LREA1, 2026-12-27);
- the "ND-500 STANDARD DOMAIN:" lines LIST-REENTRANT printed on lane 2 (ndmonlib keeps no standard
  domains of the ND-500 monitor);
- which number is taken (M64); the ND-500 form of 322B (CALLG GetSegmentNo, 1, SegmentName; W1).

2026-12-11: OWS-MAIN-A01 in nd100x --shell prints NO SUCH SEGMENT NAME and ends with MON 0B. The
monitor-call log (nd100x --mon-log, call 10 of 52) shows the answer came from 322B GetSegmentNo with
the name OWSUTIL': P+1, A 177777B, because no segment of that name is in SEGMENTS.JSON; the next 41
calls are the program's own 2B writes of the text. 322B answered as measured (MONSG); what is missing
is the OWSUTIL segment itself, which the OWS installation loads (not done in the shell's root).

## M62 - 214B GetUserName on the ND-100: register form measured and built; a remote user open (open, 2026-12-11)

sintranx BUGS S44: S3-CONFIG-E01 and S3-CONFIGURATION stopped at their first 214B because the
handler had no work part, so no ND-100 entry was generated (and the stop text said the YAML had no
calling.nd100 block, which was wrong). Now `mon_work_214B_GetUserName` serves both CPUs and the
ND-100 form is generated from the YAML: A the address of 16 bytes, X the directory index in its left
byte and the user index in its right byte, the skip return on success, P+1 with the error in A
(manual ND-860228.2 EN page 299, MAC example). Test: test_mon_handlers, four ND-100 checks.

Measured on lane 2 2026-12-11 with nd-lang probe MONUX (nd-lang docs/measurements/moncall-214b-nd100-2026-12-11.md),
A the buffer filled with 177777B, D 12345B, T 54321B: a known user (X 0, 5, 7, 10B) skips with A D T X as
loaded and writes the name and an apostrophe byte by byte, the byte after the apostrophe and the words after it
kept (ndmonlib wrote zero bytes to 16 before; YAML calling.nd100 UserName now kind text); X 11B, 77B, 377B give
250B at P+1, X 400B and 3400B give 026B at P+1, the buffer untouched and D T X kept. Test test_mon_handlers:
2 checks failed before, pass now.

Still open, stopped by name: bit 15 of X (a remote user, T the remote system name), not measured.

2026-12-22, the long names, measured on lane 2 with nd-lang probe M2UL (CREATE-USER, then 214B from the ND-100 with
a 12-word buffer filled with 177777B): CREATE-USER took ABCDEFGHIJKLMNO (15 characters, user 9) and
ABCDEFGHIJKLMNOP (16, user 10) and refused 17 characters with TOO LONG PARAMETER. 214B gave the skip with A D T X
as loaded: for 15 characters the name and an apostrophe; for 16 the 16 bytes and no apostrophe, the word after
them kept. Built for the ND-100 (test_mon_handlers, M2UL 02 to 04; the 16-character row failed before). More
than 16 in USERS.JSON is no SINTRAN user and stops by name. From the ND-500 (nd-lang probe M2U6, a direct
three-argument call after the same CREATE-USERs, a 32-byte area filled with 043B): 15 characters, the name and an
apostrophe; 16, the 16 bytes and no apostrophe; the words after the 16 bytes kept in both. Built (the ND-500 test
row failed before).

## M61 - The command class (PROTECTED COMMAND) and capitals at the @ prompt (fixed 2026-12-04; open parts below)

sintranx BUGS S37 and S35; measured on lane 2 (SINTRAN III VSX/500 L on nd100x), sintranx
`src/docs/measurements-command-class-and-case.md`.

**Class.** `mon_command_begin` refuses a command above the user's class after the lookup and before any
question: CR LF, PROTECTED COMMAND (342B), CR LF, an empty line. The command's class is column 2 of
`metadata/sintran_commands.txt` (RT = 1, SYSTEM = 2; the 31 RT and 38 SYSTEM marks agree one for one with
3COMT word 3 in NDInsight `re/command-processor/cmdtable-L07.generated.md`). The user's class is decided by
the user NAME (SYSTEM 2, RT 1, others 0), so no USERS.JSON key. How that was settled (2026-12-04, behaviour
only): the user entries of SYSTEM, RT, UTILITY and a new LANE2 differ in no field but name, index, dates,
quotas, default access and the enter count (byte 1: 1 for SYSTEM and RT); bytes 38-39 are 0 in all, 42-46
hold the user index. On pack copies with renamed entries: RT in slot 11B passed RT XYZ (ILLEGAL PARAMETER),
the slot-5 entry renamed RTX was refused; SYSTEM in slot 11B passed LIST-SERVERS (OUTPUT FILE:) and RT XYZ,
the slot-0 entry renamed SYSX was refused both. The manual says the same (ND-60.128.5,
SET-COMMAND-PROTECTION). CREATE-USER: SYSTEM with a bare RETURN to USER NAME: now prints nothing (was a stop
by name). Tests `command_line` (11 checks failed first).

**Capitals.** File names in the parameters and answers of CREATE-FILE, DELETE-FILE, LIST-FILES and COPY-FILE,
and the program word (`mon_command_program`, also its quoted refusal), are taken with a-z as A-Z. Test
`command_files` (11 checks failed first).

Open:
- A quoted name in lower case (`"abc:symb"`) is left as typed: not measured.
- A free text parameter (not a name): not measured; nothing else is changed.
- The class check for a command given through 70B by a program: not measured, not done there.
- SET-COMMAND-PROTECTION (a changed class) is not carried out; the classes are the pack's as HELP printed them.

## M58 - XMSG: the first seed of the magic numbers' random part (fixed 2026-12-05)

The XMSG kernel L03 takes the 7-bit random part of each magic number from an LCG (`ZRAND` 131152B, carved,
NDInsight `SINTRAN/XMSG/DOC/XMSG-MAGIC-NUMBER-LAYOUT-CARVED-2026-07-26.md`). Whenever its seed is 0 it
loads it from SINTRAN resident cell 004137B (`LDA I *13`). That cell is **ATIM2**, the low word of the
double word **ATIME** (004136B), the basic time units (20 ms) counted on the clock level since the system
start:

- ND's L07 SYMBOL-1-LIST: `4136B ATIM1 / ATIME`, `4137B ATIM2` (NDInsight
  `tools/sintran-segment-carver/versions/L-VSX-500/re/segments-ref/011-S3ERRL/011-S3ERRL.symbols.txt`);
  the XMSG kernel L03 symbol list has `004137 ATIM2` (`SINTRAN/XMSG/DOC/COSMOS-RE/xmsg-kernel-l03-symbols-decoded.txt`).
- NPL `MP-P2-2.NPL` 070777B, the clock driver ENT13: `ATIME; D+1; A:=A+C; AD=:ATIME` (D, the low word, +1
  each tick); ND-820023-1 (SINTRAN III-VSX System Documentation): both time counts are zero at start-up.
- Lane 2 (nd-lang probes MONXF, MONXG, `docs/measurements/xmsg-receive-wake-2026-12-05.md`): two ports
  opened one after the other got 071B then 146B on one boot and 066B then 107B on two others - each pair
  two consecutive ZRAND outputs; the values differ from boot to boot as the boot's timing does.

The fix: `mon_xmsg_start` takes a reader of ATIM2 (`MonXmsgAtim2`), called each time the seed is 0, never
once at the start; the system's reader is `mon_xmsg_system_atim2` = the low 16 bits of
`mon_clock_system_basic_units` (11B's count; 0 with the clock pinned, so pinned runs repeat). Test `xmsg`
(random: the clock read at the draw, again when the seed steps to 0, the lane-2 pairs); it did not build
against the old interface. Taken as the same in XMSG M00 (lane 2) as in L03: the M06 symbol list has the
same names; the M kernel binary was not read.

## M60 - User commands: GIVE-USER-SPACE, TAKE-USER-SPACE, DELETE-USER; what is not measured (open)

Built 2026-12-03 (`src/support/mon_command_line.c`, `src/support/mon_config.c`; test `command_line`, 42 checks failed
first, plus one wrong expectation of the new test itself, fixed). Measured on lane 2:
`docs/measurements/user-commands-and-mode-crlf-2026-12-03.md`. GIVE-USER-SPACE: questions, the
NOT SO MUCH / TWO PAGES rule, the errors, SYSTEM only. DELETE-USER: errors, USER HAS FILES, pages back, slot free.
CREATE-USER: `.` is an illegal character; a new user gets `ndfs.user_date_created` (user entry bytes 20-23,
RetroIO's key). LIST-USERS needed no change (the new checks passed at once).

**Where the directory's unreserved pages come from - a choice, not a measurement.** ndmonlib had no count of
the directory's unreserved pages, and the host tree has no directory entry. The count is a top-level key of
`USERS.JSON`, `"ndfs.directory_pages_unreserved"` (USERS.JSON is the directory's user file, so a directory
value sits at its top; RetroIO has no key for this field, so the name follows the other `ndfs.` keys). No key:
GIVE-USER-SPACE stops by name, and DELETE-USER of a user with reserved pages stops by name. Nothing sets it
from a real pack yet (ndtool / RetroIO would have to read it from the directory entry).

Stops by name:
- TAKE-USER-SPACE: every form but both parameters given by SYSTEM with a count from 0 to the user's reserved
  pages (only `TAKE-USER-SPACE LANE2,100` was measured). Taking pages a user's files hold is not checked:
  not measured.
- GIVE-USER-SPACE / DELETE-USER: an empty user name, another directory, a shortened name that fits one user,
  a character other than A-Z, 0-9, `-`.
- DELETE-USER of a user logged in at a terminal (not measured; SYSTEM logged in with files gave USER HAS FILES,
  which is checked first). Any entry in the user's host folder counts as a file.
- Inside a MODE job: the questions of the three commands (not measured).
- MAXIMUM NUMBER OF FILES : 256 of USER-STATISTICS is not stored: USER-STATISTICS is not built.

## M59 - XMSG: what is not measured in the kernel core (open)

Built 2026-12-03 (`mon_xmsg.h`, `src/support/mon_xmsg.c`, test `xmsg`: 74 of 79 checks failed before, against
a kernel that did nothing). Sources: ND's version M constants, the COSMOS Programmer Guide appendix A, the
carved magic-number routines; nothing measured on lane 2. Not known, so not given to a program yet (the
MON 200B register door, plan step 3, waits for these):

- the values a program sees for MESAD (message id) and RPORT (the "hashed magic" XFRCV gives in A);
  the core's numbers are its own (1-based table indexes);
- which free port XFOPN takes (the core takes the lowest), and which free message XFGET takes;
- XFM2P's status 2 against 3 for a local port (the core gives 2 for every local port, never 3);
- the error for each wrong argument where the guide names none; the core uses XEIPN, XENDM, XEBNY,
  XEIBP, XEIMA, XEILM, XEMFL, XENOP by their names in the constants file;
- buffer space (X4BPG pages, X5MTS bytes per task): the core counts message entries only;
- the displacement after XFRCV (the core sets 0) and after XFRES.

Stops by name (MON_XMSG_NOT_BUILT, for the door to halt on): a send to another system (network layer, plan
step 7), secure messages (XFSEC) to a port, a reply (magic -1) before anything was received,
a receive while the task already has a current message, XFWHD into a buffer under 6 bytes.

2026-12-04, letters to XROUT (nd-lang probe MONXE on lane 2, `docs/measurements/xmsg-xroute-letter-2026-12-04.md`
there): XFSND with XFSEC + XFROU + XFRRO and A 0 queues the letter for XROUT, a task of its own
(`src/support/mon_xrout.c`, `MON_XMSG_XROUT_TASK`), run at once; XSLET to a name nobody holds comes back to the
sending port as XMROU with byte 1 = XRUNN, as on lane 2. Still stopped by name: every other XROUT service, a
held name (no XSNAM yet), the secure return when the sending port has closed, XFSND to XROUT in any other
option form or with A not 0, and XFRCV in the door: its A is the sender's hashed magic number,
020000B | port << 7 | random part, and the random part waits for M58.

2026-12-05, XFRCV (nd-lang probes MONXE, MONXF, MONXG on lane 2): with no option or with XFWAK, a queued
message is received (T its type, A 020000B | the sender's low magic word, D the message id, X the length),
and an empty port gives T 0, A D X as loaded (M65, corrected the same day); XFWAK on an empty port sets the
port's wake-up bit (`mon_xmsg_port_wake`). Still open: XFRCV with XFWTF (the wait, on the program's thread -
sintranx plan-xmsg section 7), what a send to a port with the wake-up bit does to its program, and what the
020000B stands for (seen only on system 100; a sender port of 100B or more, where port << 7 reaches bit 13,
stops by name). Settled: a send from a program's second port to its first arrives on the first and is
received with or without XFWAK (MONXK H, MONXL H: T 1, A 020000B | 10B << 7 | random, D the id, X 4); MONXF
and MONXG had received on port 0 (M65).

2026-12-05, the system number, XFP2M and XFSND to a magic number: the system number is the host's
(`MonSystem.xmsg_system_number`, `mon_xmsg_system_set_number`; owner decision: a named sintranx setting, default
900; lane 2 is 100); with none given XFP2M stops by name. XFP2M: T 1, A the system, D port << 7 | random, A 0
XEIPN (MONXA E, F; MONXC I, J). XFSND with no option to a local magic number: T 1, A 1, D X as loaded (MONXA J,
MONXK, MONXL). The 020000B is settled: XFRCV's A is (system << 11) XOR the low word, carved from the XMSG
kernel L03 MFRCV 126217B-126221B (LDD 140,B; SHA ZIN 13; REXO SD DA); 100 << 11 = 020000B, and a sender port
of 100B or more no longer stops. Still open: XFP2M of a port the program does not hold, XFSND to another
system, to a stale magic number and the reply form (-1); that lane 2's M00 kernel hashes as L03 does (one
system number measured); MFRCV's other path (word 67B AND 107B = 56B gives word 143B), not decoded.

2026-12-05, XFRHD of -1 and XFRCV with XFWTF (nd-lang probes MONXH, MONXI on lane 2,
`docs/measurements/xmsg-xfrhd-current-2026-12-05.md` there): XFRHD with A 177777B reads the current message,
T 177765B (XENDM) with A D X as loaded when there is none. XFRCV with XFWTF alone answers a queued message at
once; with none the program waits on its own thread (`mon_xmsg_wait`, through the run libraries' call wait)
until a message is queued on any port, and the call is made again. Still open: what the waiting receive gives
when another program's message wakes it (taken as a receive of that message, guide 4.3.2.10; lane 2 runs one
program per probe, so not measured); XFWTF with XFWAK (stops by name); what ESCAPE does to a program waiting
there; the RT wake-up a send to a port with the wake-up bit set gives its program (no call waits for it:
135B WaitForRestart is not built); a port default message that is not also the task's current message.

2026-12-05, XFSCM (nd-lang probes MONXP, MONXQ, MONXR on lane 2, nd-lang docs/measurements/xmsg-set-current-2026-12-05.md
there): built - T 1, A D X as loaded, the message current, and the port's with D >= 0; XEIBP, XEBFC, XEIPN as
measured; XFMST of -1 built; any XFREL now leaves no current message, as lane 2 does. Still stopped by name:
XFSCM of another program's message (XEBNY by the carve) and D 0 with no port open (XENDP by the carve). The
port's current message is kept but nothing reads it yet.

2026-12-05, the ND-500 doors 512B and 513B (nd-lang probe G513A on lane 2, nd-lang
docs/measurements/xmsg-nd500-door-2026-12-05.md): they run the 200B work part
(mon_xmsg_nd500_door). Measured: XFDUM, XFOPN, XFGET, XFP2M, XFREL, XFCLS, XFDCT. Read from the NPL
only, not measured: the parameters of every other function. Stopped by name: the buffer functions
(XFREA, XFWRI, XFRRE, XFWRT), option bits above 16 bits, XFWTF, illegal functions.

2026-12-05, XFREA and XFREL with bit 15 (nd-lang probes MONXW, MONXX on lane 2, nd-lang
docs/measurements/xmsg-xfrea-bit15-2026-12-05.md there): T 100006B and 100003B, as the real XMP-100-1-B02 XMPOPNM
calls them after its XFRCV, are answered as with no option (MONXX gave the same rows with T 6); XFREA 100006B with
no current message XENDM, A D X as loaded; XFREA with X -1 at the end of the message starts again at byte 0.
XFREL of -1 (nd-lang probe MONXY): the current message released, T 1, A D X as loaded; with none XENDM. XFREA T 6
with none current: XENDM, A D X as loaded (MONXY S). Still stopped by name: XFREA with none current through the
ND-500 doors (not measured).

2026-12-05, XFMST of a received message (nd-lang probe MONXZ on lane 2, nd-lang
docs/measurements/xmsg-xfmst-received-2026-12-05.md there): T the type (2 XMROU for an XSLET letter XROUT
delivered by name, 1 XMTNO for a message sent straight to the port), A D the sender's magic number (for the
routed letter the sending port's, not XROUT's), X the length; the same by -1 and after XFREA; of a released
element XEBFC, A D X as loaded. Still stopped by name: XFMST of another program's message (not measured).

2026-12-05, XFSND with XFSEC alone (T 001014B; nd-lang probe MONYA on lane 2, nd-lang
docs/measurements/xmsg-secure-send-2026-12-05.md there): to a held port T 1, A 1, received as XMTNO; to the magic
number of a closed port T 1, A 0, and the message comes back to the sending port as XMTRE (XFRCV X XEIMA, XFMST X
the length, A D the destination's magic). Still open: XFSEC to a magic number never given or whose port is open
again (stopped by name), XFSEC with other option bits (stopped by name), and the return of a secure message whose
receiver ends while it is current (guide 4.3.2.8; not built: nothing returns it). Through the ND-500 doors the
secure XFSND runs the same work part; its door form was not measured with XFSEC.

2026-12-05, the call forms of the real XMP-500-B02 through 513B (nd-lang probes G513E to G513J on lane 2, nd-lang
docs/measurements/xmsg-nd500-forms-2026-12-05.md there): built - XFSCM with three parameters as with six
(G513E); XFRCV with XFWTF (100015B) as with no option when a message is queued, and on an empty port the wait
of the ND-100 call (G513F, G513G 13; the A5XMSG carve, MP-P2-N500.NPL 142417B-142502B); XFREA 100006B as
XFREA 6 (G513G); XFREL 100003B as XFREL 3 (G513H); XFREL with two parameters (G513I); XFCLS with two
parameters (G513J: an open port 1, again XEIPN, -1 1, a port never opened XEIPN, p2 never written). Still
stopped by name: every other function with two parameters (XFGET with two wrote a parameter that was not
passed, G513B 6, unexplained); XFCLS of port 0 (lane 2: -35B, G513J 10; not built); XFREA with none current
through the doors; XFRCV with XFWTF together with XFWAK.

2026-12-05, XFM2P (nd-lang probe G513K on lane 2 through 513B, as nd-lang's OCHATSV makes it): built - a
local open port T 1, A the port, D the system, X 177776B; another system T 1, A the low word >> 7, D that
system, X 177777B; magic 0 T 3, A 0, D 0, X 177777B; a closed port XEIMA. This replaces the core's own
guess of status 2 or 3 in T (the list at the top): lane 2 gives T 1 and tells local from remote in X. The
ND-500 door now writes p5 sign-extended in the XFRCV group, as X5RET does (MP-P2-N500.NPL 142720B). Still
stopped by name: a magic number with system 0 and a low word; on the ND-100 door, the A D X after XEIMA (the
ND-500 door writes nothing back for T < 0); what X is for a privileged owner's port (not seen).

2026-12-05, XROUT XSCRS (service 120B, create service; nd-lang probe MONYB on lane 2): the letter of
XMP-500-B02 XMPOPCN (parameter -1 the name, 2 the number of connection seats, 3 = 1) is answered as XSNAM -
XRSOK, or XRDDF when the name is held - and a letter to the name goes to the holder's port as sent, nothing
back to the sender (MONYB E, L, S; `src/support/mon_xrout.c`). Still stopped by name: XSCRS without parameter
2 or with parameter 3 other than 1, XSCRS again from the port that holds the name, and a letter to a connection
port with no seat left. Not measured: the seat count itself - a letter forwarded there takes one off, from the
COSMOS Programmer Guide ND-60.164.3 section 3.3, not from lane 2.

2026-12-05, XROUT XSNSP (service 121B; nd-lang probe MONYC on lane 2, a connection port of one seat): the
seat count is now measured - the second letter came back to its sender, not secure and still returned, whole,
byte 1 = 30 (XRBUS). The XMPINFC letter of XMP-500-B02 (parameter 1 = 1, XFROU alone, from the connection port)
is answered XRSOK on that port (4 bytes) and gives one seat back; with parameter 2 and no parameter 1 it is
answered XRMMP and gives none (`src/support/mon_xrout.c`, test `xmsg`). Still stopped by name: a SECURE letter
with no seat left, XSNSP with a count of 0 or less, XSNSP from a port that is not a connection port.

## M56 - An open of a FIFO held the thread for ever (fixed 2026-12-02)

A host file that is a FIFO, a socket or a device was opened with `fopen`, which waits for the other end of a FIFO
(sintranx BUGS S23). `mon_host_open` (`mon_path.h`) refuses anything but a plain file or a directory and never waits; every open of
the file layer goes through it. 50B stops by name; elsewhere it is a file that cannot be opened, and a side
file or USERS.JSON that is a FIFO is refused, not taken as missing. Test `sessions` (before: killed by its alarm in the first
open). The :DOM loader of nd500x uses it since 2026-12-02 (its
test `old_domain`); the loaders of nd100x (:PROG, :BPUN) open files of their own and are not covered.

## M57 - The command list at the @ prompt: what is not built or not measured (open)

Built 2026-12-02 (`mon_command_line.h`, `src/support/mon_command_line.c`, test `command_line`; new code, so its test has no
run before it): one list of commands with the doors each may come through (the @ prompt, 70B from an ND-500 or an
ND-100 program, 317B), the cut into parameters, SINTRAN III's questions, and CREATE-FILE, DELETE-FILE, RENAME-FILE,
LIST-FILES, COPY-FILE, TERMINAL-MODE, CC, LIST-USERS, CREATE-USER, SET- and GET-TERMINAL-TYPE, HELP, DATCL, WHO-IS-ON, LOGOUT,
ENTER, CLEAR-PASSWORD and CHANGE-PASSWORD at the prompt. Measured on lane 2: nd-lang
`docs/measurements/sintran-command-lines-2026-12-02.md`. The three doors of a program answer as before.

Stops by name:
- CREATE-FILE: an empty file name; a version above 1 (SINTRAN III made ;2 and ;1; the host keeps one); more pages than the disk
  has room for.
- RENAME-FILE: a new name with no type for an old file that is not :DATA; an empty old name with not several :DATA files;
  a side file of the new name left alone. Inference: 105B for a file any session has open (M55).
- An OUTPUT FILE (LIST-FILES, LIST-USERS, HELP) that is there or made new with quotes is built since 2026-12-02 (test `command_line`, 34
  checks failed first). LINE-PRINTER gives NO SUCH LOGICAL UNIT and "LINE-PRINTER" FILE ALREADY EXISTS (built 2026-12-03, measured on
  lane 2); FLOPPY-DISC-1 and TERMINAL-60 gave NO SUCH FILE NAME there, as any missing file here. By name: `""`, an unclosed quote, a new file of
  another user than SYSTEM, TERMINAL shorter than TERM, any other answer of the open. Inference: a listing that takes in its own new output file does not have it.
- CREATE-USER: an empty name (SINTRAN III made a user with no name), another directory, no free slot. SET-TERMINAL-TYPE by SYSTEM
  of another terminal, a type outside -1 to 65536.
- A line that begins with a comma; more than 8 parameters, one longer than 95 characters.
- COPY-FILE with a third parameter; TERMINAL-MODE as in `mon_command_terminal_mode`.
- TIME-USED is built (M55, CPU time). RECOVER and the other commands are not in the list (MON_COMMAND_NO_ROW).
- MODE is built as SINTRAN III does it (owner's decision, 2026-12-03; `mon_mode.h`, the shells run the lines; nd-lang
  `docs/measurements/sintran-command-lines-2026-12-02.md` section 3, the bytes from output files on lane 2); ported from
  S3CP 2026-12-09, what is open there is M100. By name here: a question inside a job of a command other than CREATE-FILE,
  RENAME-FILE, LIST-FILES, LIST-USERS (no question) and HELP, MODE (the next command line). A program reading from a job: built 2026-12-03 (LF never read, never echoed; the
  read bytes echoed into the job's output; test `command_line`, 1 check failed first, MR1 of
  `docs/measurements/user-commands-and-mode-crlf-2026-12-03.md` section 5); reading past the end of the file is
  not measured. Texts a shell prints itself (its own commands, "not carried out") go to the terminal, not the output file.

## Known differences from SINTRAN III, kept on purpose

- **No idle log-out** (owner's decision, 2026-12-03). SINTRAN III logs out a terminal where nothing was typed for 30 minutes
  (lane 2, nd-lang `docs/measurements/terminal-numbers-2026-12-02.md` section 11): 25 minutes after the last input an empty line and
  `IF NO ACTIVITY ON THE TERMINAL, YOU WILL BE LOGGED OUT IN 5 MINUTES`, then 4, 3, 2 MINUTES and `1 MINUTE`, one a minute, each over the
  last after a CR; at 30 minutes ` *** ABORTED BY SYSTEM ***`, the time line and `--EXIT--`. The console was not logged out. ndmonlib does
  not do this: a modern window is never logged out for idling.

## M55 - Sessions, log-in and user calls: what is not built or not measured (open)

**User entry keys** (2026-12-09; nd-lang `docs/measurements/create-user-entry-and-escape-function-2026-12-09.md`):
CREATE-USER now writes `ndfs.enter_count` 0 and `ndfs.last_entered` 0 as well, as the entry CREATE-USER made on
lane 2 held (test `command_line`, 1 check failed first). The lane-2 pack holds enter count 1 for SYSTEM and RT,
0 for the rest (RONNY too); a root that gives SYSTEM 17 did not take it from that pack. A USERS.JSON written by
hand still stops 44B by name for each key it lacks: those values are the pack's, not a new user's, and are not
known without one. `tools/users_json_from_pack.py` fills the six keys from a named pack (docs/users-json.md).
Open: the owner's test root (`~/sintranx-test/root`) was not filled, its sintranx was running on 5850;
GUEST is on no pack, so 44B of GUEST stops until its keys are given.

**DISABLE-ESCAPE-FUNCTION, ENABLE-ESCAPE-FUNCTION**: measured on lane 2 (same document, section 3); built since in
313a3ba, at the @ prompt and through ND-100 70B (rows in mon_command_line.c). SKATTEJAKT's text
`  SABLE-ESCAPE-FUNCTION,'` (word 022035 of its memory, byte 19002 of the :PROG) was measured too (nd-lang probes
MONSK, MONSL, MONSN): a text that begins with a space runs nothing, back at P+1 (mon_work_70B_CallCommand).
Through 70B from an ND-500 program neither is open in ndmonlib (both rows are ND-100 only).

**CPU time** (built 2026-12-03; nd-lang probes GTPC, MONPF, MONPD, MONUS, `docs/measurements/terminal-numbers-2026-12-02.md` section 11):
the run libraries report the instructions their CPU executed (`mon_cpu_executed`) and the machine's instructions a second
(`mon_cpu_rate_set`, from their own model of the machine, never a host clock). They count per user since the log-in and per
program. TIME-USED prints them (seconds; minutes and seconds) and the time logged on; 114B gives the time of the calling program's machine
(lane 2: 114B of an ND-500 program counted ND-500 time, of an ND-100 program ND-100 time). Before: 114B gave the host's monotonic clock
since the session start, and TIME-USED was not built. Past an hour it stays minutes (logged on "   61 MINS   54 SECS" after an hour at the console, lane 2). Rates: nd100x uses its speed setting (0.5275 MHz by default). nd500x has no default: owner, 2026-12-03: the ND-500's
microcode clock was about 40 MHz; its instructions a second are not known. Without its config key `cpu-instructions-per-second`,
114B and TIME-USED after an ND-500 program stop by name. Open: 330B of a terminal with a user stops by
name: its words 8 to 11 are measured (1, 1, CPU minutes, minutes logged on), the text after them is not understood; whether the ND-500
minutes count in 330B is not measured.

Built 2026-12-02: the session list (`mon_session_add`), the background program and scratch number by
terminal, the log-in dialogue (`mon_login.h`), WHO-IS-ON, LOGOUT, ENTER, CHANGE-PASSWORD and
CLEAR-PASSWORD. Measurements: nd-lang `docs/measurements/log-in-out-2026-12-02.md` and
`sessions-2026-12-02.md` (lane 2, probe MONUS). Test `test_sessions`. Before: SCRATCHnn followed the terminal
number, and an empty scratch file's object entry had byte count 0 (that check failed first; SINTRAN III:
37777777777B).

Built 2026-12-02 (`test_sessions`, 5 checks failed first; asked by sintranx S21): a host without a console takes it off the
list with `mon_session_remove(NULL)`, and its first terminal is number 1; 30B and 27B know BAK05 to BAK99 (until then
BAK01 to BAK04 only, and 30B stopped by name in the fourth terminal). BAK01 to BAK04 are measured on lane 2 and equal to the
list; BAK05 to BAK99 are from the L07 list alone, not measured.

**Terminal numbers are logical device numbers** (built 2026-12-02; nd-lang probe MONTN, terminals 1 and 47B of lane 2,
`docs/measurements/terminal-numbers-2026-12-02.md`; `test_sessions` terminals). Before: `mon_session_add(s, 0)` counted 1, 2, 3
(2 and 3 are the error device and a punch), `is_terminal` said yes to 2000B to 3077B only, and 1B, 22B and the others took any
number below 100B for the own terminal. Now: the system has a list (`mon_system_set_terminals`; default: the lane-2 pack's), 0
gives its first free terminal and never a TAD, another number must be on it. The own number is the own terminal; another terminal
of the list and a number with no device (11B, 777B) give each call's measured answer, from both CPUs where it says so (probes MONTN, MONTM,
GTNA; the table in the measurements file, sections 2 to 4). 45B and 263B take the own number as any terminal's, not as 1. 122B and 123B:
1 is the console's number, not the own terminal; a terminal with a user is his (probe GTNR; the first form, e6ffc8a, had device 1
as the own terminal, an inference that was wrong). 2B of 5 with the old test's 5 was not what DEV502 measured: 123B.
Each changed line of e6ffc8a and of the commits after it was reverted alone and a test failed, but the ND-500 entry of 310B on the own
number, which stops by name with or without it. A test of 66B on the own number was left out of e6ffc8a because it failed: its console
had no `peek_waiting`, so 66B stopped by name (M7, as it must); the test has one now.
Built 2026-12-02 (`mon_handlers`, 21 checks of 140B failed first; nd-lang probes GTNS, GTNU, GTNV, GTNX, MONTW): 140B from an ND-500
program; 41B of 0 to 77B from an ND-500 program 133B or 132B (until then an entry with a made-up name); 17B, 13B, 52B, 36B, 307B and 162B of other numbers;
263B and 45B of a TAD; 263B of 1 away from the console, of 2 and of IOFlag 1 and 2 from an ND-100 program; 511B of another number (1013B in W1).
Inference: 41B of the numbers below 100B not asked (by whether there is a device); 140B of 190, 646, 670 and 671 stops by name (programs of SINTRAN III's
system hold them); 511B of the file numbers not asked (an open file's number stops by name since 2026-12-27, test_mon_handlers
test_nd500_511B_open_file, which failed first; a number with no file open still gives 1013B, from 100B), and that its
1013B is the error return (a direct call does not see the K flag); 45B of device 1 away from the
console is measured (114054B), no inference any more.
Stop by name, not measured: 66B (a program that asked 1400B did not come back) and 313B of a TAD: a TAD is a terminal
over XMSG, which this work leaves alone, so no TAD could be connected on lane 2; 263B IOFlag 1 of a TAD from an ND-100 program, of 2 from an ND-500 one;
17B by RT (no RT program was run on lane 2: it needs the RT loader). Built 2026-12-03 (probes GTPA, GTPB): 17B by SYSTEM of a terminal nobody
uses is kept (`MonSystem.terminal_type_free`), 16B of it gives it back, a user who logs in there gets 0. 140B and 13B of another number than 1
from an ND-100 program have no calling form or an entry check in the YAML: the measured values are in the measurements file, section 7.
**Output to another terminal** (built 2026-12-02; nd-lang probes GTOT, MONOT, GTCL, `docs/measurements/terminal-numbers-2026-12-02.md`
section 8; `mon_terminal_put_other`, test `mon_handlers`). 2B, 162B and 504B of 2 away from the console come out at the console (ND-100: 2B
only; 22B and 24B give 5, ND-100 162B 140005B); after 122B of its output part another terminal takes 2B, 22B, 24B, 162B and 504B; one with a
user is refused whoever asks; 122B of 2 away from the console is -1 (here it was reserved). The host's window: `mon_set_terminal_output` or
`MonSessionHooks.terminal_output`; without one the call stops by name. 52B sets any terminal's mode, kept over log-in and log-out;
its capital letters are in force (`mon_terminal_in_byte`; the host's own prompt must call it). Before: 2 went to the own terminal, a reserved
terminal stopped 2B and was refused by the others, 52B of another terminal was kept where no read saw it.
Measured 2026-12-03 and built (nd-lang probes GTOU, GTOV, GTOW, GTOX, GTOY, MONOU): a terminal on the list with nobody logged in
(connected, before ESC, after LOGOUT) is free: 122B 0, 140B nobody; at ENTER and at PASSWORD it is not (122B -1, 2B 5), here `logging_in`.
Capital letters are made when the byte is typed: typed before 52B set the mode, read as typed; typed while it was set, capitals after it was
cleared. The queued and the stdio console convert when the byte comes in (`ConsoleIO.converts_when_typed`); a host console without the flag is
converted when ndmonlib takes the byte (nd100x converts at its terminal card, nd500x at its telnet prompt). 142B from a user's ND-500 program:
1013B, nothing printed, at the console and at 47B, by LANE2 and by SYSTEM; from an ND-100 one the program ends "ILLEGAL MONITOR CALL"
(no ND-100 form here: stops by name). 32B at 47B prints at the own terminal, as here.
Not measured or not as SINTRAN III: 511B of a reserved terminal stops by name: there the text came out, the program waited, XY CR typed there
was echoed and came back as 3 bytes as typed with W1 0; ndmonlib has no way to read another terminal's keys. A second 511B after 123B of the
input part never returned. 511B of 2 away from the console; a receiver in 8-bit mode (inference: bit 7 as its own programs send it); 1040B with
no terminal connected: 122B 0, then 2B twelve times returned normally, 123B normal (GTOY), 162B returned, 504B had not after 5 minutes (here it
returns: what a program sees there is a wait that never ends; open); the disconnect character is not kept out of the capitals; mode bits 1 to 3
change nothing; 140B of a terminal at ENTER named 23413B there (here: nobody, not built). 52B and 122B from an ND-100 program (probe MONOV, 47B): A the
address of the list of the parameters' addresses, back at P+1 with the status in A: 52B of 1 A 0 (other devices stop by name), 122B wait
flag 1 of 60B A 0 and of 1 A 177777B (wait flag 0 stops by name); the calling blocks are in this copy of the YAMLs only, the NDInsight copy
still lacks them.
Not on the list: 1560B (880), a Telefix background terminal:
@TERMINAL-STATUS 880 prints its heading and no line, as of a terminal nobody uses.
The YAMLs of 1B, 2B, 13B, 16B, 17B, 21B, 22B, 24B, 30B, 36B, 41B, 45B, 52B, 66B, 122B, 123B, 140B, 143B, 162B, 263B, 307B, 310B, 313B, 330B, 503B, 504B and 511B do not say this yet:
both copies change together, and NDInsight is not pushed now.

Open:
- **Two users, one file** (built 2026-12-02: one record for an open file over all sessions, `share_answer` in
  `mon_file_table.c`, tests `sessions` (its first form: 4 checks failed), `mon_handlers`). Not measured: 12B
  as the one that has it open, the terminal's own second open with 13B, with 12B beside its read, and beside an ND-500 open
  with 11B: stop by name. Inference: after the last opener's log-out the error is 155B; a scratch file follows
  the rule of any other. DELETE-FILE, RENAME-FILE and COPY-FILE of a file any session has open stop by name; SINTRAN III:
  FILE ALREADY OPEN, and for COPY-FILE onto one another has open FILE ALREADY OPENED BY ANOTHER USER. Codes 6 and 7 on an indexed file: 102B
  under SINTRAN III, opened here.
- Built 2026-12-02 from an ND-100 program (`test_sessions`, 16 checks failed first): 241B NewUser, 242B OldUser, the error
  returns of 44B, and 330B of a terminal with nobody logged in or at ENTER. The ND-500 forms, user RT as the caller,
  and a project password stop by name; not measured. The manual has the 1 and 2 of 241B the other way round (RT 1, SYSTEM 2).
- 44B GetUserEntry: the entry is built from USERS.JSON since 2026-12-07 (M81). Probe MC29's 21 was 025B. 241B: a
  password kept as a hash without a word stops by name.
- 241B with a shortened user name or a directory name: not measured, stops by name.
- 326B LogInStart stops by name: it starts a program on another terminal, and no calling block. Measured from an
  ND-100 program by SYSTEM and by LANE2 (probe MONLI): back at P+1 with A as loaded; the status word 0, or 177777B for a wrong
  password, no such user, a terminal that is not free or is none, no such subsystem. A program that is not dumped
  reentrant (FMAC-1408D) started too, an empty subsystem gave `@`. WHO-IS-ON has the new user at once.
- 330B TerminalStatus of a terminal with a user stops by name. Measured: name, 1, 1, 0, 0, text. CPU minutes and the
  command line are not kept. A number that is no terminal of the list: not measured, stops by name.
- CHANGE-PASSWORD with a space between the parameters, an empty new password on the command line, a word of 0;
  CLEAR-PASSWORD by RT, with an empty answer or a short name of one user; WHO-IS-ON with a parameter: by name.
- Inference: the old password of CHANGE-PASSWORD is folded like the new one; a whole user name that is also the
  start of another is that user; ctrl-A with nothing typed prints nothing.
- Not built: the line of a batch process in WHO-IS-ON, SET-AVAILABLE, the project password, mail.

## M54 - A SINTRAN file name could reach a file in the root, or outside it (fixed 2026-12-02, part open)

A '/' in a name (`../USERS:JSON`, `(LANE2)X/../../USERS:JSON`) or a user `.` or `..` gave a host path in
the SINTRAN root, where USERS.JSON lies, or above it; and an open or a 221B whose host path did not fit
took the name itself as a host path. Now `mon_translate_path` refuses a name with '/' or '\' and a user
that is empty or only dots and spaces, and nobody makes a host path of the name itself. 50B, 221B and
256B stop the program by name; CREATE-FILE likewise; 257B answers as for a file that is not there.
Test: `test_password` (52 of its 108 names reached USERS.JSON or its .TMP first).
Open: what SINTRAN III answers to such a name at 50B, 221B, 256B and 257B (DELETE-FILE: 021B, M70 cases 27, 28).

## M53 - The end of a program gave back device reservations (fixed 2026-12-02, parts open)

SINTRAN III keeps a reservation made with 122B when the program ends and gives it back at the
log-out (nd-lang `docs/measurements/log-in-out-2026-12-02.md` section 4: ND-100, 0B, 65B, a
privileged instruction, ESCAPE; `docs/measurements/many-cpus-2026-12-02.md`: ND-500, 0B). This library
cleared every session's at the end of a top-level program, then (6747d77) those of its session, and also
at 43B -1. Now the log-out gives them back (`mon_session_logout`), a program of the same session
may reserve again (status 0, measured), and a release by another session is refused.

A console that is gone (window closed, telnet line dropped, shell process ended) is one routine,
`mon_session_end`: it releases what that session holds and nothing more; a late call of its program is refused by name.
The standard console's signal handler called `exit` (status 129, the atexit functions ran inside the
handler); now it sets a flag the host looks at (`mon_console_stop_flag`), or the signal ends the
process. Test `console_end` closes a real pseudo-terminal (5 of 5 checks failed first).

Measured on lane 2 (`log-in-out-2026-12-02.md` section 4 and 5): another terminal's 122B and 123B of a reserved
device give 177777B and 140B goes on naming the holder, also after that other terminal's program ends (0B, 65B, a
privileged instruction, ESCAPE); the own program's end in any of these ways keeps the reservation; LOGOUT,
STOP-TERMINAL and a hang-up give it back. From the ND-500 (`many-cpus-2026-12-02.md` section 4): kept after 0B and
after the end by a fault, 122B by the same terminal again gives 0, 140B gives the holder.

Open: the written pages of a file connected as a segment (412B) are lost when the session ends before its program
(there is no CPU to read them from); 123B by another terminal from an ND-500 program is not measured (it stops by name; ND-100: 177777B,
still reserved); 140B from an ND-500 program gives the
RT description of the holder (023337B, BAK01, terminal 1; measured with G12V) and is not implemented.
Waiting for the YAML (NDInsight first): 122B and 123B `emulation:` with the above.

## M52 - 104B held the thread that serves every program (fixed 2026-12-02)

The call slept inside the handler, so one program's 104B stopped all monitor calls of every user
in a host with one SINTRAN thread. Under a run library it now asks for a wait (`mon_wait_time`,
mon_wait.h), which is made on the program's thread and ends with the time or the run's stop flag.
A host with no run library (nothing makes the waits) still sleeps in the call. The answers are the same
(G104, MONQV). No other handler or support routine sleeps or waits (searched 2026-12-02 for usleep,
nanosleep, sleep, poll, select, cond_wait, Sleep): the two `select` calls left are the standard console's, one with a
time of zero and one that the run libraries call on the program's thread (`mon_console_wait_block`).
Waiting for the YAML (NDInsight first): 104B `emulation.ndmonlib` says the host thread sleeps.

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

- (Void, see below: MONMC assembled with diagnostics.) From an ND-100 program (nd-lang probe MONMC, nd-lang `docs/measurements/moncall-151b-122b-343b-nd100-2026-12-11.md`): 377B and 310B, input part,
  wait flag 0 and (377B) 1, gave A 177777B at once, though the ND-500 sweep MC28 had reserved 255 and 200
  (input) with wait flag 1. The ND-100 entry answers those two as measured; why they differ is not known.
- Wait flag 0, input part, from an ND-100 program, every number 0 to 276B (nd-lang probe M122W, two runs,
  `docs/measurements/moncall-122b-wait0-sweep-nd100-2026-12-23.md`), built 2026-12-23: the list's numbers were
  reserved (A 0), every other one up to 275B came back at once at P+1 with A 177777B, and the handler now gives that.
  276B (190, which 140B found held by a system RT program) did not come back in either run, so SINTRAN III waits
  there (that it waits for that holder is NOT VALIDATED). 277B to 377B (probe M122X, the same page): 277B-361B were
  reserved (the list's), 362B-377B gave A 177777B at once, among them 373B-376B, which the ND-500 list has as reserved;
  built. 310B gave A 0 in M122X, M310A and MONMG (2026-12-23); MONMC's A 177777B (2026-12-11) is void: MONMC
  assembled with 2 MAC diagnostics (ILL. MNEMONIC IOF, RANGE EXCEEDED; its label IOF is a MAC mnemonic), and
  lane2-commands.sh did not check. MONMG (MONMC with IOF renamed IOP, 0 diagnostics) gave 377B A 177777B with wait
  flags 0 and 1, and 123B of 377B (not reserved) A 0 where MONMC gave 177777B; ndmonlib's 123B gives A 0 there too (a
  part nobody holds, mon_release_device -2; test MONMG L). Built: 310B takes the list's path (A 0). 400B to 777B (probe M122Y, one run, the same page): reserved 400B-420B, 440B-443B, 450B-470B, 515B, 516B,
  520B, 526B, 530B, 540B-543B, 700B, 701B; every other number A 177777B at once, among them 500B, 501B, 503B-507B, 517B,
  521B, 527B, 532B-537B, 544B-553B, 561B, 562B and 600B-602B, which the ND-500 list has as reserved. So with wait
  flag 0 from an ND-100 program the ND-500 list is wrong in many places; why the two differ is not known. 1000B to
  3377B (probe M122Z, one run, all 1280 numbers): reserved 1000B-1006B, 1040B-1052B, 1116B, 1146B, 1157B, 1200B,
  1206B, 1211B, 1213B, 1223B, 1272B, 1273B, 1305B, 1306B, 1342B, 1374B, 1400B-1411B, 1540B, 1560B, 1730B, 2120B,
  2226B-2231B, 3200B; every other number A 177777B at once. Built: 0 to 3377B are answered from the measured set
  (nd100_wait0_input). 3400B and up stays stopped by name: SINTRAN's lookup LOGPH takes groups up to 37B (3777B),
  but groups 34B-37B are generated empty, so 3400B-3777B read past the table (3403B reserves an RT description and
  its release stops the machine, nd-lang moncalls-122b-rootcause-2026-11-30.md); above 3777B the worker's error
  exit was not measured. 276B (probe M276A, 2026-12-24): wait flag 1 A 177777B at once; wait flag 0 did not come back in 120 s and
  ESCAPE ended the program with USER BREAK AT the call's return address. Built: the call waits with no limit
  until the run is stopped (the holder, a system RT program, never gives it back here); with no run library to
  wait in it stops by name. Still stopped by name: 3400B and up, the output part with wait flag 0, and a
  reserved number that is busy.
- Wait flag 0, OUTPUT part, from an ND-100 program, 0 to 377B (nd-lang probes M122O and M122P, lane 2, SYSTEM on
  terminal 1, 2026-12-24, MON lane low), built 2026-12-24: reserved (A 0 at P+1, given back with 123B) 1-3, 7, 17B,
  44B-47B, 52B-77B, 200B-235B, 276B, 277B; every other number A 177777B at once at P+1. 276B output was reserved, where
  276B input waits. M122O came back to @ after 371B with no E printed; M122P, started at 372B, ran to its end (372B-377B
  A 177777B); why M122O ended after 371B is not known. Still stopped by name: the output part above 377B, and a
  reserved number that another program holds (busy).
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

## M3 - 214B GetUserName: no form from PLANC-500 names a user (three-argument form fixed 2026-11-30, two parts open)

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

Fixed 2026-11-30 for the three-argument form (nd-lang `docs/measurements/moncall-214b-2026-11-30.md`,
probes G2A to G2J, one 214B call per program): the first call of a program names the user
(the name, an apostrophe, zero bytes to 16), 250B for a slot no user holds, 26B for a
directory index no user has; names come from USERS.JSON. MC25 had made its three-argument
call after another 214B call, and a second call in a program gives 260B. Open, and stopped by
name until understood: the second call (260B) and the five-argument form (21B).

2026-12-01: the second call is settled. ADA-COMPILER-A00 on lane 2 made five 214B calls (three
arguments) in one compile, each a normal return with the name and an apostrophe (nd-lang
`docs/measurements/moncall-237b-214b-2026-12-01.md` section 3); the 260B came through
MON-CALL-LIB-A00 (probe G2K now traps inside that library on its second call). Every call is
answered alike now. Still open: the five-argument form (21B), and the bytes after the
apostrophe, which were not zero in ADA's direct calls.

2026-12-12: the linker's call is measured (nd-lang `docs/measurements/linker-214b-162b-2026-12-12.md` section 1,
LNK2 on lane 2). LINKER-B01 calls 214B when a file name is typed without a user (LIST-STATUS LNKT:DOM, a name
given to LIST-STATUS or LIST-DOMAINS), right after 143B: three arguments, directory 0, the own user index; SINTRAN
III answered with the name and the linker printed `(PACK-ONE:LANE2)LNKT:DOM`. This library already answers that
form the same: traced under nd500x --monitor (OPEN-DOMAIN "LNKT", LIST-STATUS LNKT:DOM as GUEST) the call was
`(0,11B)`, answer `GUEST'`, printed `Domain: (PACK-ONE:GUEST)LNKT:DOM;1`. Nothing to change. The second 214B site in
LINKER-B01:DOM (B002C240) was not reached by any command; the open parts above stay.

2026-12-22 (MON lane high, nd-lang probe M2U5 on lane 2, direct calls through DEFINE-ENTRY 37000000214B, the name a
descriptor of 16 bytes filled with 043B): three arguments (0,0), (0,0), (0,11B), (0,0) each gave the normal return
with the name, the apostrophe and 0 to byte 16 - the zero bytes as built. Five arguments (0,0) and (0,11B), remote
flag 0, a 64-byte remote-system descriptor: the normal return with W1 1015B, nothing written in either area. Built
(test test_gusna_214B, 2 checks failed before). Still open: the 21B through MON-CALL-LIB (a 32-byte name; that form
still stops by name), what 1015B means, a remote flag other than 0, and why ADA's direct calls saw bytes that were not
zero after the apostrophe (ADA's area may be longer than 16 bytes: NOT VALIDATED).

2026-12-23 (MON lane high): 1015B is SINTRAN III's own error number for "ND-500(0) error:  Wrong number of
parameters in monitor call" - its 334B text, measured on lane 2 (metadata/sintran_334b_texts_high.txt, probes MON3H,
MON3I, MONH3). So the direct five-argument call is refused as a wrong parameter count, the number left in W1 and no
error return taken (M2U5 printed N). The handler already gives that; only its comment changed. The ND-500 entry of
GUSNA crosses the uncarved MFELL/CALLPROC bridge (NDInsight mon-analysis 214B-GetUserName), so where SINTRAN counts
the parameters is not read.

2026-12-23, measured (nd-lang probe M2U7 on lane 2, direct calls, (0,0) as user LANE2, the name a 16-byte
descriptor, the remote flag printed after the call): three arguments LANE2', routine value 0; four arguments with
remote flag 0 and with 1 the same as three, the flag unchanged; five arguments with remote flag 1 and -1 W1 1015B,
nothing written, the flag unchanged. Built (test test_gusna_214B, the 4 M2U7 checks failed first): four arguments
answered as three with the flag kept; five with a 16-byte name descriptor W1 1015B whatever the flag. Still open:
the 21B through MON-CALL-LIB (a 32-byte name, stops by name), a remote user (bit 15 of X from the ND-100, stops by
name), and ADA's bytes after the apostrophe.

## M4 - 21B InUpTo8Bytes: the end of the buffer (built as measured 2026-12-24; 8 bytes after a wait and other devices open)

Done for the measured cases (probe MC26): up to 8 bytes or through the break character,
through the descriptor, NoOfBytes in the second parameter. A device other than the own terminal is refused by name.

2026-12-24, MON lane low (nd-lang probe M21R, ND-500, lane 2, LANE2 on terminal 1, SetBreak 1, run ~/mlow-m21r): "AB"
typed ahead with no break character: 21B came back at once with NoOfBytes 2 (101B 102B). Nothing typed: the call
waited; "C" was typed and it did not come back in 20 s; after RETURN it came back with C and the CR (303B 215B),
NoOfBytes 2. Built (test_inupto8bytes_21B_as_sintran, 2 checks failed first): a call that finds bytes takes what is
there; a call that had to wait is woken only by a break character, or (NOT measured) by as many bytes as it takes.
Not measured: 8 or more bytes typed with no break while the call waits; why the typed-ahead AB came back without the
parity bit and the C with it.

## M5 - 503B InputString keeps its own break rule (fixed, commit f74abf0)

Fixed by commit f74abf0: 503B's own rules for strategies 1 and 2 are gone; every 503B read
uses the break and echo tests every read shares (`mon_break_test`, `mon_echo_test` in
mon_terminal_state.c), with SINTRAN's tables BRK0..BRK6 carved from segment 044-S3IDPIT. 503B
sets the terminal's own tables from its BreakStrat and EchoStrat (carve NINST 141360B, nd-lang
moncall-503b-432b-327b-2026-12-01.md section 11, probe G503K); strategy 9 and up, and a
negative value other than -1, keep the table the terminal has (commit af52be6). ndmonlib's 503B
with 9 before any SetBreak uses the terminal's table as it is, the same table 313B and 21B see;
that one case was not measured on lane 2 by itself (G503K set a table with 4B first). Checked in the code
2026-12-24: src/handlers/mon_503B_InputString.c has no break rule of its own.

## M6 - 13B ClearInBuffer: only the own terminal (MODE job measured 2026-12-24)

Done for the own terminal (probe MC26: the typed-ahead bytes are gone). Any other device is
refused by name; it was not measured.

13B keeps the input of a console fed by a script (a pipe, a file, a MODE file): the console
has no `discard_typeahead` there (commit fb8bfc8). What real SINTRAN III does with 13B while
a program reads from a MODE file was not measured; the ND Linker calls 13B at start and is
run from MODE and job files, so reading the script away cannot be right, but the rule is
not measured.

Measured 2026-12-24 (MON lane low, nd-lang probe tools/image/nd100-probes/M13M.MAC, lane 2, WSL ~/mlow-m13, as
SYSTEM, `MODE (SYSTEM)M13J:MODE,,` with the lines `@M13M`, `ABC`, `@DATCL`): 13B with T 1 took the normal return,
and the 1B reads after it got 101B 102B 103B 015B, the next line of the MODE file; the job then went on with DATCL.
So SINTRAN III keeps the MODE input at 13B, as ndmonlib does. The terminal showed `SA 000101B 000102C 000103
000015`: a letter of the line came out between the probe's numbers. Which side writes those letters, and when, was not read.
Still open: 13B of any other device (refused by name), and 13B in a batch job.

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
  a MODE file runs there (ndmonlib's MODE console, mon_mode.c, has none either).

## M8 - made-up answers in calls the ND compiler and linker use (fixed 2026-11-30, two parts open)

Measured under SINTRAN III (nd-lang probes MC30 and MC31, nd-lang
`docs/measurements/moncalls-m8-2026-11-30.md`) and traced under nd500x (which function numbers
the ND tools really call). What the library does now:

- 143B ExecutionInfo: the directory and user index of the current user, from
  `USERS.JSON` in the SINTRAN root (`mon_config_get_user_index`, docs/users-json.md). SINTRAN III gives the
  slot of the user entry: SYSTEM 0 (MC25), LANE2 in slot 11B 9 (MC29), M8C in slot 13B 11
  (MC31), directory index 0 each time. A user the file does not name stops the call by name.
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
  through #MON_P was not changed. Where the block size goes: found 2026-12-23, see the next point.
- 327B function 4: five parameters gave 1015B; the form SINTRAN III takes was not found.
- Carve notes for the two 327B points above (L07 carve, 006-S3FS, read 2026-12-23; nd-lang
  `docs/measurements/moncall-503b-432b-327b-2026-12-01.md` names MCTAB[327B] = MFFSC 111563B). MFFSC
  takes the function from B-frame word 1 (T on the ND-100) and jumps through the table at 111600B:
  functions 1, 2 and 3 to 111640B, 4 to 111630B, 6 to 111623B, 7 to 111617B, 8 to 111613B, 5 and 9 to
  11 through pointer words (112007B, 112240B, 112020B, 112023B). Function 2 (111640B on): the
  datafield from LOGPH, then 111677B `LDA ,X 14` and `STA ,B 2`: the block size is word 14B of the
  file's object entry and goes only into B-frame word 2. Word 2 is A on the ND-100 (MONWA: 400B in A),
  so the call writes no parameter of its own. Where the ND-500 side hands back that word (W1 or
  nothing) is in the ND-500 interface (5MPM), which was not read: NOT VALIDATED. Function 4 (111630B):
  `STA I 135`, then `JPL I 135` to 113312B (GTYPR, the 006-S3FS routine the NDInsight 327B folder
  calls "not reachable"; it is reached from here), then A into B-frame word 2, X into word 0 and D
  into word 3. Words 0 and 3 are X and D: probe M327F on lane 2 (2026-12-23, run by MON lane high) gave the new
  values in X and D (built in 24855bc). The 1015B for five parameters is
  not raised in MFFSC; it comes from the ND-500 side's parameter count, not read. Probe nd-lang
  `tools/image/nd100-probes/M327F.MAC` (function 4 on an open file and on the terminal) has been run; see 24855bc. Function 2 from the ND-500, called
  directly (nd-lang probe G327W, lane 2, 2026-12-23: our planc output with the 327B MONITOR_CALL changed by hand into
  `call 0xf80000d7,$3,fn,fileno,BlockSize`, W1 stored after it): on G503D:DATA open with access 1 and with access 2
  the normal return, W1 0 and BlockSize 400B; on the terminal (1) the error return, W1 133B, BlockSize kept. So the
  ND-500 side hands B-frame word 2 back in the third argument. Built: ndmonlib writes the block size in words (400B,
  only 512-byte blocks measured) into the third argument. Through MONITOR_CALL (G327) the PLANC variable kept -7: the
  package does not hand SINTRAN the variable itself; that nd500x running the real package keeps -7 with this change
  was NOT VALIDATED (it needs nd500x built with this ndmonlib, then G327 under nd500x --monitor).
- 327B function 4 from an ND-100 program, measured 2026-12-23 (M327F on lane 2, D 22B, X a buffer of 177777B): on
  a file opened with access 0 the skip, A as loaded, D 140000B, T 4, X 1, the buffer kept; on the terminal (A 1)
  D 114054B, X 3. So D is GTYPR's TYPRING word (114054B is what 45B gives for unit 1) and X its status (1 open for
  write, 3 also a terminal): carve words 3 and 0. Built (test_nd100_327B, 2 checks failed first; D and X are now
  results, given back as loaded by functions 1 to 3). Still open: function 4 on a file opened with another access
  or on another device (stops by name), why the file's TYPRING is 140000B where 45B gave 40000B for the scratch
  file (bit 15 5IOBT: GUESS, NOT VALIDATED, that it follows the access), and the ND-500 form (1015B for five
  parameters).

## M9 - 70B CallCommand: only CREATE-FILE (2026-11-30; overtaken, one part open)

Rechecked 2026-12-24 (MON lane low) against the code and the later entries:

- "Every other command stops the program by name": no longer so. 70B goes through the SINTRAN III command list
  (`metadata/sintran_commands.txt`, `mon_command.c`); from an ND-500 program a name that fits none, or more than
  one, of the 29 commands it may give takes the error return 174B and prints nothing
  (src/handlers/mon_70B_CallCommand.c, measured in nd-lang tests/moncall M70; fixed under M22). Many commands are
  carried out since, each under its own entry (for example M93, M120, M136, M140, M145, M154, M155, M175, M177,
  M197, M204); a command not built still stops by name and is recorded by `mon_command_record`.
- CREATE-FILE: a `(USER)` prefix and a quoted name are taken now (mon_command.c, the UE installer's form and probe
  MC42); the rest of the forms is under the entries above.
- The manual says the program ends on an error in the command; for FILE ALREADY EXISTS, ILLEGAL CHARACTER IN
  PARAMETER and NOT DECIMAL NUMBER it did not (MC41 to MC44). Measured 2026-12-24 (nd-lang probe
  tools/image/nd500-probes/M9E.PLNC, ND-500 program, lane 2, WSL ~/mlow-m9e): DELETE-FILE, RENAME-FILE, EXPAND-FILE
  and SET-FILE-ACCESS of a file that is not there each printed CR LF, NO SUCH FILE NAME, CR LF (the empty line after
  it in the probe's output is the CR LF its own report line starts with), and `CREATE-FILE M9EA:TOOLONGTYPE,0`
  printed TOO LONG PARAMETER the same way; every one took the normal return (ERRCODE 0) and the program went on to
  its END. Compared 2026-12-24: DELETE-FILE and SET-FILE-ACCESS already gave this; RENAME-FILE (no ND-500 door),
  EXPAND-FILE (no row) and CREATE-FILE with an 11-letter type ("not measured") stopped. Fixed: RENAME-FILE has the
  ND-500 door and prints NO SUCH FILE NAME for an old file not there from an ND-500 program; EXPAND-FILE has an
  ND-500 row that prints NO SUCH FILE NAME for a file not there and stops by name for one that is there; a type of
  11 letters or more prints TOO LONG PARAMETER. Test test_callcommand_70B_errors_nd500_M9E (three of five failed
  first). Still open: RENAME-FILE of a file not there from an ND-100 program, EXPAND-FILE of a file that is there,
  a type of 5 to 10 letters, and the errors of other commands.

## M10 - 2B, 22B, 162B: the error answers (fixed 2026-11-30, one part open)

Measured under SINTRAN III VSX/500 L on nd100x, from ND-100 programs (nd-lang probes MONP1 to
MONP5, `tools/image/lane2-nd100.sh`) and from PLANC-500 programs on the ND-5000 with
ON ROUTINEERROR reading ERRCODE (probes MC47, MC48, `tools/image/lane2-probes.sh`); nd-lang
`docs/measurements/moncalls-m10b-errors-2026-11-30.md`. Both CPUs give the same code; nothing
is printed for any of these:

| Call, device | SINTRAN III | before | now |
|---|---|---|---|
| 2B, 777B | 123B | 030B | 123B |
| 2B, 100B (the scratch file, open for random access) | 123B | wrote the byte | 123B |
| 2B, 101B (not open) | 123B | 132B | 123B |
| 2B, a file opened with access 2 | 123B | wrote the byte | 123B |
| 22B, 777B / 100B / 101B | 240B | 030B / 174B / 174B | 240B |
| 162B, 777B, ND-500 | K set, 123B | printed the text | K set, 123B |
| 162B, 100B / 101B, ND-500 | K set, 123B, the status argument not written | 174B, 52 in a fourth argument | K set, 123B, the fourth argument not written |
| 162B, 777B / 100B, ND-100 | no skip, 140002B in A | printed / 52 in A | no skip, 140002B in A |

The scratch file 100B is open when a program starts (43B on it succeeded, MONP5 test 2), as
ndmonlib has it (opened with access 2); 50B then gave 101B. The 2B rule now: only a file open
with access 0, 4 or 5 takes a byte. Access 2 is measured; 4 and 5 are taken as sequential
writing from their names (not measured). The 162B ND-100 value comes from the YAML (`calling.nd100.return.error_status`,
generated into the return), not from the work part.

Still open:

- What 140002B in A means for 162B on the ND-100: closed 2026-12-12 from the L07 carve (025-S3IRPIT; nd-lang
  `docs/measurements/linker-214b-162b-2026-12-12.md` section 3). 3OUTS (112671B) calls 112130B; a file number
  (100B-177B, mask 177700B at 112173B) or a device with no datafield (112201B JXZ) goes to 112247B: SAA 2,
  ORA 140000B (cell 112262B), so 140002B; the same ORA gives 140005B on the path at 112211B (SAA 5, reserved by
  another). The handler names both (`OUTS_ND100_NOT_DEVICE`, `OUTS_ND100_RESERVED`); the answers did not change.
  What bits 15 and 14 stand for is not named in the carve (the NPL source of 3OUTS is not in the P2 build).
- Whether SINTRAN III writes 162B's fourth CALLG argument on an error: PLANC-500 makes the
  two-argument form only.
- 2B and 22B to numbers above 177B, measured 2026-12-11 from an ND-100 program on lane 2 (nd-lang
  probe MONTF, `docs/measurements/moncall-2b-22b-devices-above-177b-2026-12-11.md`): 377B, 400B,
  7777B and 77777B give 123B for 2B and 240B for 22B, as ndmonlib; 200B and 1000B give 5 (DEVICE NOT
  RESERVED) for both, where ndmonlib gives 123B and 240B. Those numbers are devices of the lane-2
  generation; which numbers SINTRAN has as devices is not in ndmonlib's device model, so 200B and
  1000B stay different (not fixed). A sweep of every number 200B to 3777B (probe MONTG) hung on lane 2
  with no output and was not used.
- 2B to every number 200B to 3777B, measured 2026-12-11 on lane 2 one by one in chunks (nd-lang probes
  MONUE to MONUL, `docs/measurements/moncall-220b-2b-devices-nd100-2026-12-11.md`), built: 5 DEVICE NOT
  RESERVED for 200B-235B, 276B-277B, 500B, 540B-543B, 1000B-1005B, 1040B-1052B, 1236B-1247B, 1251B,
  1253B, 1255B, 1257B, 1261B, 1400B-1411B, 1540B, 1560B, 3300B-3311B (mon_lane2_device_not_reserved);
  123B for every other number up to 3400B. Still open, stopped by name: 1206B took the byte with the
  skip return (which device it is is not known); 3401B ended the program with ERROR 14 OUTSIDE
  SEGMENT BOUNDS at 35363B (BAK01); 3402B-3777B not measured (3402B-3477B not reached, the run from
  3500B hung with no answer). 22B on these numbers: only 200B and 1000B measured (5); ndmonlib still
  gives 240B for the rest of the list, open.
- D after 2B, 22B and 64B, measured 2026-12-11 on lane 2 (nd-lang probes MONUA, MONUB,
  `docs/measurements/moncall-64b-2b-22b-d-register-2026-12-11.md`): on the error return and on the
  skip return D holds what A holds, whatever D held before; ndmonlib gives the same registers in
  nd100x --shell. The 041504B MONTF printed is not seen with the calls made back to back. Nothing to fix.
- 2B to a file open with access 4 to 9 was not measured.

## M12 - the calling: blocks against the handlers (2026-11-30)

The `calling:` blocks of the 22 calls real programs use (nd-lang
`docs/design-nd100-monitor-frontend.md` section 1.4) were written from the manual's MAC and
assembly_500 examples (NDInsight `Developer/MON/calls`, `metadata/calls` here) and each `nd500`
part was checked against what the handler reads. The handlers have not moved to the
fetch / work / return split yet, so the generator skips these blocks (it lists them). Where a
handler and the example differ (the YAML was not changed to fit the handler):

| Call | Manual example | Handler |
|---|---|---|
| 66B InBufferSpace | 1 argument; the count in W1 | also writes the count to a second argument when there is one |
| 3B SetEcho | 3 arguments always | needs only 2 (reads the table only for strategy 7) |
| 71B DisableEscape, 72B EnableEscape | 1 argument | 0 arguments are taken as device 1, not 157B |
| 221B CreateFile | 3 arguments | needs only 1; a missing StartAddress is 0, a missing NoOfPages 1 |
| 44B GetUserEntry, 151B GetRTAddress, 330B TerminalStatus | (the call) | not implemented: the registry marks them so and the dispatcher refuses them before the handler runs |

Agree: 0B, 1B, 16B, 32B, 36B, 43B, 50B, 70B, 100B, 143B, 214B, 307B (and 2B, 22B, 162B, whose
blocks are generated).

Not known from the manual, marked in the blocks: whether the ND-100 forms of 3B, 32B, 70B, 71B,
72B and 100B skip on success (their examples show nothing after the MON); how the ND-500
string parameters of 32B, 44B, 50B, 70B, 151B and 221B are passed (the examples say
STRINGDATA; the handlers read a [length:4][address:4] descriptor or the text itself, marked
`inferred: true`); the size of
330B's buffer (the example's H BLOCK 25B is 42 bytes, the parameter text says 44). None of the
ND-100 forms of these 19 calls has been run under SINTRAN III except 43B and 50B (MONP5) and
143B (MONP1).

Rechecked call by call 2026-12-24 (MON lane low), against the handlers and the measurements since:

| Call | Now |
|---|---|
| 3B SetEcho | settled: the generated ND-500 entry takes three arguments as the manual's example (fewer give 157B); the ND-100 form measured, back at P+1 with the registers as they were (nd-lang tests/moncall/golden/nd100/M3.out) |
| 71B DisableEscape, 72B EnableEscape | settled: one argument, fewer give 157B (no more device 1 for 0 arguments); the ND-100 forms measured for devices 1, 0, 777B, 100B, 177777B, back at P+1 (golden M71.out, M72.out) |
| 44B GetUserEntry | settled for the ND-100: built and measured (probes MONUS and UE44, lane 2; the handler's header) |
| 151B GetRTAddress | settled for the ND-100: built and measured (probes MONMC and RTA151, lane 2), back at P+1 every time; the ND-500 form still stops by name, not measured |
| 66B InBufferSpace | settled: probe MC27 (lane 2, nd-lang docs/measurements/moncalls-lane2-break-2026-11-30.md section 3b) called `MONITOR_CALL(66B, 1, v)` and printed v = 3 with QWE typed ahead, 0 with nothing: the program gets the count in the second argument, as the handler gives (the manual lists NoOfBytes as an output parameter too). Whether SINTRAN or the run library's #MON_P stores it is not told apart; the program sees the same |
| 221B CreateFile | settled 2026-12-24: no measurement has fewer than 3 arguments (nd-lang tests/moncall M221, all cases pass 3), so 1 or 2 arguments now stop by name instead of taking a start address of 0 and a page count of 1 (test_command_line create_file_few_args_stops, failed first) |
| 330B TerminalStatus | settled 2026-12-24 as stale: the call is built for the ND-100 from probe MONUS (lane 2, BUGS M55), the rest stops by name, the ND-500 form stops by name (not measured); the buffer is 44 bytes, the 22 words of the manual's MAC example (*+26/) |

The ND-100 skip question: the ND-100 forms of 3B, 32B, 70B, 71B and 72B are measured now (golden files of the same
names, probe MONQM for 32B); 100B's ND-100 form is settled for a background program (2026-12-24): nd-lang probe RTLA on lane 2 (LANE2 and SYSTEM,
docs/measurements/moncall-220b-54b-rt-2026-12-12.md section 2), 100B of an RT description printed ERROR 00
ILLEGAL MONITOR CALL and 100, and the program ended; built (mon_work_100B_StartRTProgram, test RTLA in test_calling;
it failed first). 100B from an RT program, and of an address that is no RT description, stop by name (not
measured). The ND-500
string parameters of 32B, 50B and 70B are read as the PLANC-500 probes pass them (a [length:4][address:4]
descriptor, else the text); a raw STRINGDATA operand other than what the Monitor Call Package hands over was not
measured.

## M13 - 2B to device 0 printed the byte (fixed 2026-11-30)

SINTRAN III: 2B with device 0 takes the byte, prints nothing and returns normally (ND-100:
the skip return, A and T as they were; ND-500: K clear). Measured under SINTRAN III VSX/500 L
on nd100x with its ND-5000, twice on two boots, the same both times (nd-lang tests/moncall M2
case 05, `docs/measurements/moncall-t1-2b-2026-11-30.md`).

Before: the work part sent devices 0, 1 and 2 to the console, so device 0 printed the byte.
Now: device 0 is taken before the device-class routing and returns success with nothing
written (`src/handlers/mon_2B_OutByte.c`). Tests: `test/unit/test_calling.c`, M2 case 05 on
both CPUs.

Not known: what SINTRAN III does with the byte; nothing was seen on the terminal.

## M14 - 2B to device -1 gave 123B on the ND-500 (fixed 2026-11-30)

SINTRAN III: 2B with device -1 gives 127B "File number out of range" from a PLANC-500 program on
the ND-5000 (the CALLG word is 37777777777B) and 123B "Not open for sequential write" from an
ND-100 program (177777B in T); nothing printed on either. Same measurement as M13 (M2 case 06).

Before: 123B on both CPUs. Now: the work part gives 127B for a number above 177777B. Only the
ND-500 fetch (a 32-bit word) can hand over such a number; the ND-100 fetch gives the 16 bits
of T, so 177777B still reaches the 123B case. Tests: `test/unit/test_calling.c`, M2 case 06 on
both CPUs.

Not known: only -1 was measured. Where between 200000B and 37777777777B the 127B answer
starts, and whether 22B or other calls answer a large number the same way, is not measured.

## M15 - 43B, 16B, 71B, 72B: the answers to numbers that are no file or terminal (fixed 2026-11-30, ND-100 part built; other cases open)

Measured under SINTRAN III VSX/500 L on nd100x with its ND-5000, twice on two boots, the same
both times (nd-lang tests/moncall M43, M16, M71, M72 and M143, stage T2;
`docs/measurements/moncall-t2-2026-11-30.md` there). ND-500 = a PLANC-500 program with
ON ROUTINEERROR; ND-100 = a MAC program, the number in T.

| Call, number | SINTRAN III, ND-500 | SINTRAN III, ND-100 | ndmonlib before | now (ND-500) |
|---|---|---|---|---|
| 43B, 101B (not open) | normal | skip | 132B | normal |
| 43B, 777B, 0, 1 | normal | skip | 127B | normal |
| 43B, -3 | normal (37777777775B) | 127B (177775B) | 127B | normal |
| 16B, 777B, 100B, 101B | 1003B, type not written | 33B (777B), 2 (100B, 101B) | type 6 written, success | 1003B |
| 16B, -1 | 174B, type not written | 33B (177777B) | type 6 written, success | 174B |
| 71B, 72B, -1 | 174B | back at P+1, A as it was | success | 174B |
| 71B, 72B, 0, 777B, 100B | normal | back at P+1, A as it was | success, on that device | success, on the own terminal |

1003B is "Error in monitor call", from the manual's list of error returns from monitor calls
from the ND-500 (Appendix A, p. 582); `MON_ERR_ND500_MON_CALL_ERROR` added. 143B agreed
(0 1 1 and the user index).

Tests: `test/integration/test_mon_handlers.c` `test_m15_43B_16B_71B_72B_as_sintran`.
YAML: `calling.nd500.measured` and `calling.nd100.measured` of the five calls, and the 43B
`return_contract` errors, from NDInsight.

Still open:

- The ND-100 answers above (127B for 43B -3, 33B and 2 for 16B, P+1 with A as it was for 71B and
  72B) are built through the generated ND-100 entries; checked 2026-12-11 by
  `test_nd100_m15` (all rows of the table, passing when written: the entries were already there).
- 16B to another terminal number (one that is a terminal): measured since (nd-lang probe MONTN, terminals 1 and
  47B of lane 2, an ND-100 program: the terminal's type, 0 for one nobody uses) and built in e6ffc8a
  (`mon_is_other_terminal` in mon_16B_GetTerminalType.c); see "Terminal numbers are logical device numbers"
  above. From the ND-500 it was not measured.
- 16B's value on the ND-500 was 120002B after Linker B01 had been told terminal type 2 in the
  same session (inference: the 2 is that type, 120000B is not known); ndmonlib gives its own
  type word. The probe prints it as T (machine-dependent), so this is not compared.
- Which numbers between 200000B and 37777777777B give 174B is not measured (only -1).

## M16 - the file program H03: three answers differ from SINTRAN III (fixed 2026-12-23)

Fixed 2026-12-23. Run again on nd500x (nd-lang `tools/oracle/planc500-oracle.sh`, with a user list that gives GUEST
pages), H03 printed its stored `H03.out`: FILESIZE 1556 and `0 BLOCKSIZE` with no error were already right. The
third answer comes from the library's 50B access 0 (`W`), then 62B: ndmonlib gave the host file's length (3024
bytes), SINTRAN III gives 0. nd-lang probe MOWZ (lane 2, `tools/image/nd100-probes/MOWZ.MAC`): ten bytes written,
access 1 then 62B gave 12B; access 0 then 62B gave 0 at once; access 1 and 2 after that close gave 0. Now
`mon_file_bytes_in_file` gives the sequential-write count from the open on. Test:
`test_62B_after_sequential_write_open`. Not checked against this build: H03 itself, until nd500x carries it.

The first report:

nd-lang `tests/oracle/filelib/H03.PLNC` (OPEN, OUTPUT, FILESIZE, INPUT, BLOCKSIZE, CLOSE of the
real PLANC-LIB) run under SINTRAN III VSX/500 L on nd100x with its ND-5000 (once, lane-2 run
2026-11-30, nd-lang `docs/measurements/moncall-t2-2026-11-30.md`), against nd500x with ndmonlib
67a0037 (its `H03.out`):

| Step | SINTRAN III | nd500x + ndmonlib |
|---|---|---|
| FILESIZE after OUTPUT of records 1 and 3 (20 bytes each) to a new file opened 'WX' | 1556 | 2048 |
| `0 BLOCKSIZE(f)` | no error | 124 (174B Illegal parameter) |
| FILESIZE of a file just opened 'W' (sequential) | 0 | 2048 |

Which monitor calls the library makes for FILESIZE and BLOCKSIZE is not traced yet; that is the
first step (the calls, then a probe per call in tests/moncall, then the fix). The same run
confirmed M15 for CLOSE: a second CLOSE of a closed number and CLOSE of 77 (never opened) give
no error (H03, H09).

## M17 - 36B, 307B: devices other than the own terminal, and output (fixed 2026-11-30, closed 2026-12-22)

Measured under SINTRAN III VSX/500 L on nd100x with its ND-5000, twice on two boots (nd-lang
tests/moncall M36 and M307, the two calls answered alike; `docs/measurements/moncall-t2-2026-11-30.md`):

| Device, IOFlag, flag | SINTRAN III, ND-500 | SINTRAN III, ND-100 (A) | ndmonlib before | now (ND-500) |
|---|---|---|---|---|
| 1, 0 or 1 or 2, 0 or 1 or 2 | normal | 0 | input: normal; output, 2: stopped by name | normal |
| 0, 0, 0 | 1003B | 177777B | normal (taken as own terminal) | 1003B |
| 777B, 100B | 1003B | 177777B | stopped by name | 1003B |
| -1 | 174B | 177777B | stopped by name | 174B |

Tests: `test_m17_36B_307B_as_sintran`; the ND-100 answers (A 0, 177777B in A) are built and checked by
`test_nd100_m17_m18_m21` (2026-12-11, passing when written). Another terminal: measured since (44B gives 1003B, at 47B the own number normal and 1 or 2 1003B; probes GTNX,
GTNA, MONTW). No Wait on output and IOFlag 2, measured 2026-12-22 on lane 2 (nd-lang probes M2NW, M2NV, M2NX, user
SYSTEM on terminal 1): 307B and 36B with IOFlag 1, flag 1, gave P+1 and A 0; 2000 bytes by 2B after it all came out,
none took the error return; flag 0 gave A 0 again. With IOFlag 2 the same, and a 1B with nothing typed after it
still waited (ESCAPE after 200 s), so IOFlag 1 and 2 do not put input in No Wait. ndmonlib keeps nothing for
them, as measured (test test_nd100_m17_36B_307B_output). A full output buffer (a slow line) was not reached on lane
2, whose terminal takes the bytes as fast as they come; host output here never waits either, so that case does not
arise.

Audit 2026-12-27, answers with no measurement (left as they are until lane 2 answers; new-planc probe M3NW,
lane2-commands/M3NW.cmds): a No Wait flag of 2 or more is taken as on (only 0 and 1 change anything measured; 2
gave the normal return, its effect not read); a device number other than those asked (1, 2, 0, 777B, 100B,
177777B, and MONTW's 47B, 44B, 61B, 1040B, 11B, 77777B) gives 1003B (177777B from the ND-100), an open file's
number included. M3NW asks an open file's number, devices 5 and 41B, and flags 2 and 3 followed by a 1B.
Measured 2026-12-27 (lane 2, M3NW, boot 556, WSL ~/mlow-keep/b556-transcript.txt): the answers stay as they were.
307B of the open file 101B, of device 5 and of device 41B gave A 177777B; flags 2 and 3 on the own terminal gave A 0
and put input in No Wait (the 1B after each came back at once, P+1, A 3); flag 0 then gave A 0. Test
test_mon_handlers test_nd100_307B_m3nw (a pin of what was already answered; nothing to fix, so nothing failed first).

## M18 - 66B, 1B, 62B, 76B: numbers that are no file or terminal, and the scratch file (fixed 2026-11-30, ND-100 part built; other cases open)

Measured under SINTRAN III VSX/500 L on nd100x with its ND-5000, twice on two boots, from both
CPUs (nd-lang tests/moncall M66, M1, M62, M76; `docs/measurements/moncall-t2-2026-11-30.md`).
The scratch file 100B is open (random access) when a program starts.

| Call, case | SINTRAN III, ND-500 | SINTRAN III, ND-100 | ndmonlib before | now (ND-500) |
|---|---|---|---|---|
| 66B device 1 | normal, count 0 (nothing typed) | skip, A 0 | normal | normal |
| 66B devices 0, 777B, 100B, 101B | 240B | skip, A 0 | stopped by name (0: taken as own terminal) | 240B |
| 66B device -1 | 174B | skip, A 0 | stopped by name | 174B |
| 1B 777B | 124B | P+1, A 124B | 030B | 124B |
| 1B scratch file 100B; 101B (not open) | 124B | P+1, A 124B | 003B (end of file); 132B | 124B |
| 1B -1 | 127B | P+1, A 124B | 030B | 127B |
| 62B scratch file | normal, its size | skip | normal | normal |
| 62B 0, 777B, 101B | 132B | P+1, A 132B | 127B for 0 and 777B | 132B |
| 62B 1 | 133B | P+1, A 133B | 127B | 133B |
| 62B -1 | 127B | P+1, A 132B | 127B | 127B |
| 76B scratch file, size 0 | normal | skip | 174B | normal |
| 76B scratch file, sizes 1 and -2 | 174B | skip | normal for 1 | 174B |
| 76B 777B | 132B | P+1, A 132B | 127B | 132B |
| 76B -1 | 127B | P+1, A 132B | 127B | 127B |

Tests: `test_m18_66B_as_sintran`, `test_m18_1B_62B_76B_as_sintran`. Still open:

- the ND-100 answers are built and checked by `test_nd100_m17_m18_m21` (2026-12-11, passing when
  written): 1B 777B and -1 P+1 with 124B; 62B 777B and -1 132B, 1 133B; 76B 777B and -1 132B; 66B reads
  the device from T (settled by probe MONP6, nd-lang moncall-t2-2026-11-30.md batch 4): 0, 777B, 100B,
  101B and -1 P+1 with 240B. 66B device 1 from the ND-100 is not in that test (the test console cannot
  count waiting bytes and stops it by name);
- 76B size 0 and 1B on access 3: measured 2026-12-23 (nd-lang probe M18C on lane 2, an ND-100 program). After 76B
  20B words, 117B block 1 read word 20B; after 76B 0 (skip return) 117B block 1 read word 0, so size 0 is in force,
  where ndmonlib had kept the old size. Now 76B 0 sets it; 117B reads from byte 0; 120B, 7B and 10B with size 0
  stop by name (not measured). 1B on the file opened with access 3 gave P+1 with 124B twice, as ndmonlib already
  did. Test `test_m18c_76B_size_0_1B_access_3`. Still open: access 7, other terminal numbers for any of the four.

The lane-4 runner (nd-lang `tools/moncall/run-host.sh`) now opens the scratch file
(`PLANC_SCRATCH_FILE=1`), as nd500x does by default.

## M19 - 35B OutNumber printed a 16-bit signed number without the SINTRAN III form (fixed 2026-11-30, ND-100 part 2026-12-11)

ndmonlib printed `42` for 35B(1, 42); SINTRAN III VSX/500 L (nd100x with its ND-5000) printed ` 42D`
(nd-lang tutorial `ch18/T1806`). Probes ON35 to ON35D (nd-lang `tools/image/lane2-probes.sh`,
nd-lang `docs/measurements/tutorial-sintran-2026-11-30.md`) showed the forms: the whole 32-bit
word without sign; format 8 a blank, 11 octal digits and B; 16 eight hex digits and H; 2 the 32
bits in a group of 2 and ten of 3, each followed by a blank; every other format (10, 0, 1, 3, 7)
a blank, the decimal digits and D, and ` 0D` from 3147483648 (2^31 + 10^9) up. Fixed in
`mon_35B_OutNumber.c`; test `test_outnumber_35B_as_sintran`.

ND-100 form built 2026-12-11 (closed): nd-lang probe ON35N on lane 2 (nd-lang
`docs/measurements/moncall-35b-nd100-2026-12-11.md`): T the format, A the number, back at P+1.
Format 8 prints a blank, six octal digits right-aligned with blanks and B (`     52B`, ` 177777B`);
format 10 a blank, a minus or a blank and five decimal digits right-aligned with blanks (`     42`,
` -    1`, ` -32768`); formats 16, 2, 0, 1, 3, 7, 9 and 17 print nothing. Test
`test_outnumber_35B_nd100` (16 checks failed before: the call stopped with no ND-100 form).

## M20 - 256B and 327B function 3 gave the wrong user on Windows (fixed 2026-11-30)

Both took the user from the host path by looking for `/` only; on Windows the path translation
writes `\` between the parts, so the name came back with another folder as the user (nd-lang
`host_unit_mon` failed on the Windows runner). Both now use `mon_path_owner`, which takes `\` too
on Windows. Test `test_path_owner` (the Windows case is built on Windows only).

## M21 - 3B SetEcho: the device number and strategy 8 (fixed 2026-11-30, ND-100 part built)

Measured under SINTRAN III VSX/500 L on nd100x with its ND-5000, twice on two boots, from both
CPUs (nd-lang `tests/moncall` M3, `docs/measurements/moncall-t2-2026-11-30.md` batch 4).

| Case | SINTRAN III, ND-500 | SINTRAN III, ND-100 | ndmonlib before | now (ND-500) |
|---|---|---|---|---|
| own terminal, strategies 0, 7 (table all set, all clear), -1, 2 | normal | P+1, registers as loaded | normal | normal |
| strategy 8 | 174B | P+1, A 10B (as loaded) | normal | 174B |
| device 777B, device 0 | normal | P+1, A 0 (as loaded) | 64B for 777B | normal |

The device number is not looked at, as the manual says for a background program ("the user's
terminal is assumed"); every program ndmonlib runs is one, so the handler sets the own terminal.
Strategies above 8 were not measured and stop the program by name. Test `test_m21_3B_as_sintran`.
The ND-100 form is built (P+1, the registers as loaded); strategy 8 from the ND-100 checked by
`test_nd100_m17_m18_m21` (2026-12-11, passing when written). Open: whether the ND-100 call refuses
strategy 8 at all (it does not skip, and A held what was loaded).

## M22 - 70B CREATE-FILE refused a file name with a hyphen, and stopped on a command that does not exist (both fixed 2026-11-30)

nd-lang `tests/moncall` M70 (SINTRAN III VSX/500 L on nd100x with its ND-5000, both CPUs, twice
on two boots): `CREATE-FILE M70-A:DATA,0` made the file, printed nothing, normal return. ndmonlib
took only A-Z and 0-9 in the name and stopped the program by name. It now takes a hyphen after
the first character too (only that was measured). Test: the M70-A case in `test_callcommand_70B_create_file_M10`.

`XYZZY-QUUX 1` (no such command) gave 174B on the ND-500 (case 05, also probe MC43). ndmonlib
stopped the program by name on every command but CREATE-FILE, because it had no list of the
SINTRAN III commands, so it could not tell a word that is no command from a command it does not
carry out. Fixed at the root:

- the command list: `HELP,,,` on SINTRAN III VSX/500 L, logged in as SYSTEM, 2026-11-30, 252
  commands, kept in `metadata/sintran_commands.txt` and as a C array in
  `src/support/mon_command.c` (nd-lang `docs/measurements/sintran-commands-2026-11-30.md`);
- the commands an ND-500 program may give with 70B, 29 of them, from the manual (ND-860228.2 EN
  page 99);
- the matching rule, measured at the console and through 70B (M70 cases 06 to 12 on both CPUs):
  split at `-`, each part of the name the start of the same part of the command, no more parts
  than the command; a name equal to a command is that one. For an ND-500 program the name is
  matched against the 29: `CRE` made the file there (only CREATE-FILE starts with CRE among
  them), while among all 252 five commands do.

What ndmonlib does now, for an ND-500 program (`include/ndmon/mon_command.h`): no fit, or more
than one, gives the error return 174B and prints nothing, as SINTRAN III did (cases 05, 06, 09
to 12); one fit that is CREATE-FILE is carried out; one fit that is any other command stops the
program by name, as before. Tests: `test/unit/test_command.c` (the C list is the data file; the
matching cases) and the M22 cases in `test_callcommand_70B_create_file_M10`.

The ND-100 answers differently (same cases, through 70B from a MAC program): more than one fit
printed an empty line and `AMBIGUOUS COMMAND`, normal return; no fit ran the word as a program
(`"XYZZY-QUUX"`, `NO SUCH FILE NAME`, normal return). ndmonlib has no ND-100 calling form of 70B
yet, so this handler is reached from the ND-500 only; the ND-100 answers are written down in
`mon_command.h` for when the form is made. Not measured: a name equal to one of the 252 commands
that is not one of the 29, from an ND-500 program (ndmonlib gives 174B, as for WH, which fits
only such commands); `COPY` (equal to a command and the start of COPY-FILE) through 70B - at the
console it ran COPY.


## M23 - 50B OpenFile and 221B CreateFile: answers that differ from SINTRAN III (fixed in part 2026-11-30 and 2026-12-02, three points open)

nd-lang `tests/moncall` M50 and M221 (SINTRAN III VSX/500 L on nd100x with its ND-5000, both
CPUs, twice on two boots; nd-lang `docs/measurements/moncall-t2-2026-11-30.md` batch 5), against
nd500x (lane 3a) and the PC (lane 4) with ndmonlib before this change:

| Case | SINTRAN III, ND-500 | ndmonlib before | now |
|---|---|---|---|
| 50B a file open for write, opened again (access 1, or 3 after 2) | 116B File already opened for write by you | opened it again | 116B |
| 50B access -1 on a file open for write, or on a file that does not exist (nd-lang tutorial ch19/T1902: OPEN with access Q, which PLANC-LIB passes as -1) | 104B, before the name | 104B | 104B |
| 50B access 11 on a file that does not exist | 056B | 104B | 056B: 10 and 11 pass the code check (inference), the name is looked up |
| 221B `M221-A` (no type) | makes `M221-A:DATA` | made `M221-A` with no type | `M221-A:DATA` |
| 221B a contiguous file of 4 pages | 0 bytes in the file | filled with 4 * 2048 bytes | 0 bytes |
| 221B `"M221-F"` (in quotes) | 021B Illegal character in parameter | made a file | 021B |

Still open:

- **50B access code 10 on the ND-500**: SINTRAN III took it (a new name in quotes was opened,
  normal return; a file open for write gave 105B, not 116B). Both open a file that is there
  (nd-lang tests/oracle/filelib/H02, OPEN with WRITE and READ, printed "open" under SINTRAN III,
  two boots), and ndmonlib now opens it, the host file for read only. Not measured, so the
  program stops by name: a transfer through such a file (1B, 2B, 24B, 117B, 120B, 412B, 503B,
  504B), 11 on a file open for write, and codes above 11. The ND-100 gave 104B for 10 and 11 (12B and 13B), and for 13B on a
  file that does not exist: there the code is checked before the name. These two cases run only
  in the ND-100 probe of nd-lang (`M50.cases` cases 06 and 10).
- **221B page counts: fixed 2026-12-02.** -1 pages gave 067B Contiguous space not available and
  7777777B pages 075B No more pages available for this user, on both CPUs; ndmonlib made the file.
  The order of the checks is read from the carved code (006-S3FS MCRFI 115430B, CUSED 55206B) and
  measured with nd-lang probes ALC1 and ALC2 on lane 2 (nd-lang
  docs/measurements/moncall-221b-pages-2026-12-02.md): 021B and 076B first; 0 pages an indexed
  file, nothing charged; a negative count 067B; used + count over reserved 075B; no room 067B with
  the charge given back; a refused create leaves no file. Now `mon_file_create_pages` in
  mon_file_table.c does this for 221B and for CREATE-FILE through 70B. The user's counts are in
  USERS.JSON (`ndfs.pages_reserved`, `ndfs.pages_used`, RetroIO's key names); without them a
  count above 0 stops the program by name. The file's pages go in its side file
  (`ndfs.pages_in_file`), and 54B/DELETE-FILE give them back. Emulator choices, not SINTRAN
  facts: the room is the host disk's free space in 2048-byte pages (a host folder has no runs of
  pages, so "contiguous" is not checked); giving pages back on delete is inference (the delete
  path was not traced or measured). Tests: `test_221B_pages_as_sintran`. Still open: an indexed
  file's pages as it is written are not charged (SINTRAN's GPAGE charges CUSED), and what
  FILESIZE or a random read past the end of a contiguous file gives is not measured.
  2026-12-22, lane B probes QCF and QC1 to QC9 on lane 2 (as SYSTEM, the forms the 14 test-system programs use,
  ~/laneB-keep/q221b): 41B pages and 1 page with A D 0 a contiguous file of 33 and 1 pages, 0 bytes, charged
  exactly those pages; with 0 pages any start address (A D 47B 155022B, 0 1, 1 0, 177777B 177777B) an indexed
  file, the skip return, A as loaded; the same name again 076B; (SYSTEM)...:SAVE made; T and X kept. With pages
  above 0 the start address is used (QC7: 100B), which M118 refuses on a PC folder. The ND-500 (G221Q) the same:
  start 47B with 0 pages made the file, with 1 page 072B. The four 0-page rows are now tests (test_mon_handlers,
  QC4 to QC8) and pass as ndmonlib was; nothing needed changing. The 68th page of the QCF run did not come from
  221B (each create charged exactly its pages in two runs); SYSTEM's count at the start differs from boot to boot.
- A file already open, opened again: measured 2026-12-01 with nd-lang probe G5DA on lane 2 (ND-500):
  2 then 2, 0 then 0 and 1 then 2 give 105B; 2 then 1 gives 116B; 1 then 1 opens it again.
  ndmonlib answers so (`open_again_answer` in mon_file_table.c, test_open_twice_50B_as_sintran);
  every other pair stops the program by name. LINKAGE-LOAD-H02 opens its DESCRIPTION-FILE:DESC
  with 2 twice and goes on after 105B; with 116B it printed `Fatal error on the "DESCRIPTION-FILE"`.
  Not measured: the other pairs, and the ND-100.

Tests: `test_m23_50B_221B_as_sintran`. The YAML of 50B and 221B (emulation and calling.measured,
logged under changes:) from NDInsight.

## M24 - 16B on the ND-100: the error codes for a device that is no terminal (fixed 2026-11-30, one part open)

16B GetTerminalType has an ND-100 entry since 2026-11-30 (mon_nd100_16B, generated from the
calling block; the handler moved to the work part mon_work_16B_GetTerminalType). On devices 0
and 1 it answers as SINTRAN III does: skip return, the type in A. On any other device the work
part gives the ND-500 answers (1003B, or 174B above 177777B) and the ND-100 entry puts that code
in A. SINTRAN III VSX/500 L gave an ND-100 program 33B for 777B and 177777B, and 2 for 100B and
101B (nd-lang tests/moncall/golden/nd100/M16.out cases 03 to 06). The work part does not know
which CPU called, so it cannot give both. Open: the work part needs the calling CPU, or the
calling block a per-CPU error map; then the M16 ND-100 cases 03 to 06 are equal.

Fixed 2026-11-30 with a per-CPU error map in the generated return (nd-lang
docs/design-nd100-monitor-frontend.md section 4.2: the difference between the CPUs is data in the
calling block, not a branch in the handler). The work part gives the codes the ND-100 program got:
33B No such logical unit (777B, 177777B, any number that is no terminal and no file number), 2 Bad
file number (100B to 177B, the file numbers; 102B to 177B not measured, an inference from that
range), 174B above 177777B. 16B_GetTerminalType.yaml has calling.nd500.return.error_map 33B ->
1003B and 2 -> 1003B, cited to M16; tools/gen_mon_calling.py turns it into a switch on constants in
mon_return_nd500_16B, so the ND-500 answers are as before (1003B, 174B for -1). No lookup at run time.
Test test_calling (test_16B_errors), both CPUs.

With no type set, SINTRAN III gave A 0 (cases 01, 02); ndmonlib gave a built-in 6. Fixed
2026-12-12 (owner decision): mon_terminal_type_default gives 0 when neither NDMON_TERMINAL_TYPE
nor ND500X_TERMINAL_TYPE is set, so 16B answers 0. A front end sets the type of a terminal when
it opens it with mon_set_terminal_type(device, type) (include/ndmon/mon_terminal_state.h).
Test test_terminal_types (16B with no type set).

The fix also changed two programs of nd-lang whose expected output came from nd500x with the old
ndmonlib: `tests/oracle/filelib/H03`, `H04`, `H08` print FILESIZE 1556, 1050 and 1040 where
they printed 2048 (a file made by 221B holds no bytes now), and `tests/tutorial/ch19/T1905` now
prints what SINTRAN III printed (size 1040, nd-lang BUGS.md B10). 1556 after records 1 and 3 is
what SINTRAN III gave in M16; M16 stays open for FILESIZE after a sequential open (0 under
SINTRAN III).

## M25 - 317B ExecuteCommand answered success without doing the command (fixed 2026-11-30)

`src/handlers/mon_317B_ExecuteCommand.c`: with no runner registered (`mon_set_execute_command`),
or when the runner said the name is no program it knows (result below 0), 317B gave the normal
return and did nothing. A program that asked for a command was then told it was done. What
SINTRAN III does for such a command through 317B was not measured.

Fixed: both cases now stop the program by name, as an unknown monitor call does. Every 317B call
is written down like 70B (`mon_command_record_317`: a line "MON 317B UECOM: ..." always printed
for stopped and refused, and a count in `mon_command_summary`). A program the runner ran gives
success; one that ran and failed keeps 174B. Test test_executecommand_317B_M25.

70B was checked for the same fault and has none: every path either carries out the command
(CREATE-FILE), gives the measured 174B (a name with no match, or more than one, from an ND-500
program), or stops by name; a runner that answers done for a name that is no command now stops
too. Every 70B call is written down (`mon_command_record`, `mon_command_summary`).

## M26 - 256B FullFileName did not resolve an abbreviated name (fixed 2026-11-30)

`src/handlers/mon_256B_FullFileName.c` looked for the name as given and nothing else, so an
abbreviated name gave 056B. 256B is the call that turns an abbreviation into the full name
(Monitor Calls ND-860228.2, 256B). The ND Linker B01 asks it for every file of SPECIAL-LOAD; the
FORTRAN auto job says `SPECIAL-LOAD (SYSTEM)FORTRAN-LIB LIBRARY` (the ND Linker manual
ND-860289.2 section 4.3 gives `(SYSTEM)FORTRAN-LIB-K`), the file is FORTRAN-LIB-K02:NRF, so the
library was never loaded and a FORTRAN-500 link left #CLS, #EXCEPT and #FIO undefined.

Fixed: a name that is not found as given is matched as an abbreviation with the same rules 50B
uses (`mon_resolve_abbrev`): the own user first, then SYSTEM for a name that names no user; one
match gives that file's full name, more than one 057B, none 056B. Test
test_fullfilename_256B_abbreviation. Not measured on SINTRAN III: the matching rules are the ones
50B already follows; what 256B gives for an abbreviation there has not been run.

Measured 2026-12-23 on lane 2 (nd-lang probe M2NF, run as SYSTEM), the own user before and after 241B NewUser:
as SYSTEM, BACKUP-SERV (only UTILITY's BACKUP-SERV-I05:PROG) and LINKAGE-LOAD (only UTILITY's LINKAGE-LOAD-H02:UTIL)
gave 056B and FMAC-1408D gave (PACK-ONE:SYSTEM)FMAC-1408D:PROG;1. After 241B UTILITY both UTILITY names were found
there and FMAC-1408D still in SYSTEM; after 242B OldUser BACKUP-SERV gave 056B again. So the own user is the one
241B made, then SYSTEM. ndmonlib already answered all nine cases this way; test test_fullfilename_256B_after_241B.
A name that fits a file of the own user and one of SYSTEM (nd-lang probe M2NG, lane 2, 2026-12-23, as SYSTEM after
241B UTILITY, the files put with ndtool): QQAB (UTILITY QQAB-TWO:DATA, SYSTEM QQAB-ONE:DATA) gave UTILITY's, not
057B; QQXY (the whole name in both) UTILITY's; QQAB-O SYSTEM's; after 242B QQAB and QQXY gave SYSTEM's. So SYSTEM is
looked in only when the own user has no match. ndmonlib gave the same (test_fullfilename_256B_after_241B, passed with
the code as it was).

## M27 - 45B GetTypeRing: the own terminal (unit 1) and a file that is not open (fixed 2026-11-30)

`src/handlers/mon_45B_GetTypeRing.c` gave status 0 for unit 1, the user's own terminal, because
file 1 is not in the file table and `is_terminal(1)` is false. The FORTRAN-500 K02 runtime reads
that status before WRITE(1,...) and stopped with 106B "not write access". A unit that is not open
gave success with zeros.

Measured on SINTRAN III VSX/500 L (lane 2, nd-lang probe G45, 2026-11-30), outputs set to 7777B
before the call:

| case | return | error | typing | status | file number |
|---|---|---|---|---|---|
| unit 1 (own terminal) | normal | 0 | 114054B | 3 | 1 |
| unit 100B (the scratch file) | normal | 0 | 40000B | 1 | 100B |
| unit 110B (not open) | error | 002B | 7777B | 7777B | 7777B |

Fixed: unit 1 gives status 3 and file number 1; a unit that is not open (and no terminal) gives
002B and leaves the outputs. Test test_gtypr_45B_as_sintran.

The TYPING word (fixed the same day). It is the TYPRING word of the device data field, "device
type bits and ring" (ND-60.112.01 SINTRAN III System Documentation Appendix A - Data Fields,
section 4 "Bits in TYPRING": bit 15 5IOBT INBT/OUTBT allowed, bit 14 5RFILE File, bit 12 5ISET,
bit 11 5COM, ...). ndmonlib gave 0 for unit 1 and the file number for an open file. The
FORTRAN-500 K02 runtime copies the word into the unit's control block and tests bit 15; with 0 it
never set the unit's output routine, and WRITE(1,..) called address 0 (PROTECT VIOLATION at
08003D3FH, a CALLG through word 24 of the unit-1 block at 08000F30H). Now unit 1 gives 114054B and
an open mass-storage file 40000B, the values measured above. Test test_gtypr_45B_as_sintran.

Still not measured: TYPRING of a terminal opened as a file (gives 0) and of other terminal kinds;
whether a file open for write gives other bits than the scratch file.

## M28 - 54B DeleteFile looked outside the SINTRAN root, and DELETE-FILE through 70B stopped (fixed 2026-11-30)

`src/handlers/mon_54B_DeleteFile.c` built the host path with `mon_build_host_path`, which puts no
SINTRAN root and no user folder in front of the name: it looked for `NAME.TYPE` in the working
folder of the emulator, took no user, no access rule and no version, and passed `..` and `/`
through to the host. DELETE-FILE through 70B CallCommand stopped the program by name.

Measured on SINTRAN III VSX/500 L (lane 2, nd-lang tests/moncall M70 cases 13 to 28,
2026-11-30, ND-500 program as LANE2 and ND-100 program as SYSTEM, the same answers on both;
every case with the normal return, the text printed after an empty line):

| DELETE-FILE ... | answer |
|---|---|
| M70-K:DATA (there) | deleted, nothing printed |
| M70-K:DATA (gone) | NO SUCH FILE NAME (056B) |
| M70-L:DATA (M70-LA and M70-LB there) | AMBIGUOUS FILE NAME (057B) |
| DEL-FI M70-LA:DATA | deleted |
| M70-LB (no type) | NO SUCH FILE NAME |
| M70-LB:D | deleted |
| (RONNY)TEST:SYMB | NOT DIRECTORY ACCESS (070B), also as SYSTEM |
| (NOUSR)M70-K:DATA | NO SUCH USER NAME IN MAIN DIRECTORY (047B) |
| M70-M:DATA;2 / ;1 | NO SUCH FILE VERSION (074B) / deleted |
| ../M70-K:DATA, M70\K:DATA | ILLEGAL CHARACTER IN PARAMETER (021B) |

Fixed: one delete routine in the file layer, `mon_file_delete` (mon_file_table.c), used by 54B and
by DELETE-FILE through 70B. The name is checked by `mon_check_sintran_name` (mon_path.c): '.',
'/' and '\' give 021B, so no name leaves the root; the user (named, else the logged-in one) must
be in the root's user list (`mon_config_get_user_index`); the file is found in that user's folder
as given or as the one abbreviation that fits. 54B gives these numbers as its error return (an
inference: 54B itself was not measured). Test test_delete_file_70B_54B_as_sintran.

Open, each stops the program by name: an open file; a friend with directory access; a name found
only under SYSTEM; '*' and other characters; a (DIR:USER) part; a missing file of another user
(which answer comes first). Also open: what a real compiler deletes through 54B under nd500x
has not been looked at; a name found nowhere gives 056B, as before.

## M29 - 217B GetAllFileIndexes with four arguments: the fault is in the MON-CALL-LIB-A00 library, not SINTRAN (fixed 2026-11-30)

Probe G2I (nd-lang `docs/measurements/moncall-214b-2026-11-30.md` section 3, lane 2) stopped with
a protect violation, a DATA write at logical address 13B, right after a four-argument
`MONITOR_CALL(217B, ...)`. The inference written here first, that SINTRAN III writes RemoteFlag
through a fifth argument word, was wrong.

What it is (nd-lang `docs/measurements/moncall-217b-library-2026-11-30.md`): PLANC's
MONITOR_CALL calls the routine #MON_P of MON-CALL-LIB-A00, not the monitor. Traced in nd500x on
probe G2K, its 217B path calls the monitor with five arguments, its own arguments 2 to 5 and 7
(FileNo, DirIndex, UserIndex, ObjectIndex, RemoteSystem), then `W STZ IND(B.50B)` clears its 6th
argument (RemoteFlag), copies bit 7 of DirIndex into bit 0 of it and clears bit 7 of DirIndex. It
does that for any number of arguments, so with four it writes through stale words of its frame.
G2K trapped at program address 5621B, logical 3B, and G2M at 6623B, logical 3B, on lane 2 and in
nd500x alike: the emulator already does what SINTRAN III and the ND-5000 do, and nd500x needs no
change. The manual's assembly_500 example agrees: DirIndex bit 7 marks a remote file, and SysId
is an optional 5th argument for a remote file; there is no RemoteFlag word in the monitor call.

Fixed here: the handler wrote 0 into a 5th argument as "RemoteFlag"; that word is SysId, which the
manual writes only for a remote file. It is no longer written. Lane 2 probe G2N (six-argument
MONITOR_CALL, so the library passes a 16-byte buffer as SysId) gave 0 11B 13B and RemoteFlag 0,
the RemoteSystem buffer left as it was; nd500x gave the same apart from the object index (an
emulator choice). Test test_guioi_217B (five- and four-argument monitor forms).

Not measured: what SINTRAN III writes into SysId for a local file (the library's buffer is not
the caller's, so G2N cannot show it); a remote file.

## M30 - 334B GetErrorMessage: the bytes after the apostrophe (open)

SINTRAN III VSX/500 L wrote the first 64 bytes of the caller's buffer for every error number
(nd-lang probes G334 and G33A on lane 2, 2026-12-01: the last 64 of 128 bytes kept the + they
were filled with). The text and its apostrophe come first; the bytes after the apostrophe held
parts of earlier messages - SINTRAN's own message buffer, which it does not clear (in G334 the
first call already had "AM" after "NO SUCH FILE NAME'"). ndmonlib writes the text and the
apostrophe and leaves the rest of the 64 bytes as they were. A program that reads past the
apostrophe would see other bytes than under SINTRAN III. To close it, the contents of SINTRAN's
message buffer would have to be known: where it is, what writes it besides 334B, and what it holds
after a boot. Not known.

From an ND-100 program, built 2026-12-23 (test test_334B_nd100_tails, every number failed first): the bytes after
the apostrophe are not left-overs. SINTRAN copies whole words of its text to the caller, ((apostrophe index + 1) >> 1)
+ 1 of them (the copy at 107526B-107574B, L07 025-S3IRPIT, read in order), so 0, 1 or 2 bytes follow the apostrophe,
and they are the bytes after the text in its text table (segment 014-S3ERRP). Measured on lane 2 for every number 1
to 377B (nd-lang probe MONH2) and every number of sintran_334b_texts_high.txt (MONH3), the buffer filled with 177777B:
each tail is the same in every call, whatever came before (MONH1: 56B gave "AM" after 47B, 1, 1000B and 2000B alike).
The same text can have two tails (Unknown: ND for 1065B, PT for 2300B), so they are kept by number
(metadata/sintran_334b_tails.txt). A number with no measured tail stops by name. Still open: the ND-500 form above,
which writes 64 bytes, so the buffer's bytes after the words copied.

Carve so far (MON lane high, 2026-12-24; read in the NPL, nothing in ndmonlib changed):
- 334B from the ND-500 is not one of the calls the level-12 driver answers itself: MCHANDEL (MP-P2-N500.NPL
  137006B-137371B) answers 2TUSED, 2CLOCK, 333B, 347B, 376B, 377B and 500B-523B, and sends every other call through
  NORMMC to 5RRTWT, which restarts the ND-100 "shadow" process to do the call on level 1 (NDInsight
  SINTRAN/ND500/MON/ND500-MON-CALL-ROUTING-MAP.md section 2).
- Data goes back to the ND-500 from a per-process buffer in the ND-500 message bank: the message word ABUFA (+140B)
  points at it, and the write back sets N100A from ABUFA, N500A to the caller's address and NRBYT to the byte count,
  then micro-function 3WMED (DVIO/DVINST in RP-P2-N500.NPL 130470B-130506B; 2CLOCK in MP-P2-N500.NPL 137166B-137210B
  with 34B bytes).
- GUESS, NOT VALIDATED: the 64 bytes 334B writes are this buffer, NRBYT 100B, and the bytes after the text are what
  earlier calls of the same process left in it. That would fit G33B (zeros after a fresh start, earlier texts after).
- Not found: the level-1 shadow-process code that runs a forwarded call, copies its results into ABUF and sets the
  byte count. It is not in the NPL subset (P2 build only); it has to be found in the L07 carve. Until it is read, it
  is not known which other calls write the same buffer, so the left-over bytes cannot be built. Also not explained:
  after NO SUCH FILE NAME' the ND-500 form gave AS in G33B and AM in G334, while the ND-100 form always gives AM
  (MONH1).

Second carve round (MON lane high, 2026-12-24; NPL and L07 segment bytes read, nothing in ndmonlib changed):
- What 5RRTWT restarts (MP-P2-N500.NPL 132152B-132225B): it takes the message out of the execution queue, reads the
  process description from the message word XADPR, marks it restarted by the driver (F5BUFF) and calls RTACT on it.
  Every ND-500 process description is built with MFUNC = RTBAK (macro PRSDC in s3vs-4.symb). RTBAK
  (132454B-132504B, "remove ND-100 program from I/O-wait") takes the process's RTRES, the ND-100 program that
  reserved the process, out of its wait. So the forwarded call is finished by that ND-100 program where it waits.
- GUESS, NOT VALIDATED: that program waits inside MON 60B, in the ND-500 system monitor code of segment 030-S3SM5
  (entered through 5NOPAR, FPT2ENTRY 040003B -> 5FP2E 142231B, ND500-SYSTEM-MONITOR/README.md), and that code reads
  the parameters, runs the call and writes the answer back through ABUF.
- The "MON dispatch vector table" of re/030-S3SM5-routine-map.md section 2 (word 040060B + MON number) does not hold
  up as read: no word in any carved segment points at 040060B, the words just before it (040024B-040061B) are flag
  patterns (140000B, 040000B, 001000B, 000200B), not addresses, and the word for 334B is 0 (as for 50B OpenFile);
  333B gives 126417B and 335B 126441B. Not used for anything here.
- Not found: the code that takes the woken ND-100 program from the wait to the forwarded call's work, and so the
  place where ABUF is filled and NRBYT set for 334B. The next step is to find the wait itself: the instruction after
  the I/O-wait in the MON 60B path that RTRES sits in (follow 5FP2E 142231B in 030-S3SM5 to its wait), or catch it
  live on lane 2 with a breakpoint on 5RRTWT and stepping the woken program.

Third carve round (MON lane high, 2026-12-24; 030-S3SM5 listing re/030-S3SM5.dis read; nothing in ndmonlib changed;
no lane-2 run, Windows commit was 131.9 GB of 143.7 GB, above the 125 GB limit):
- 5FP2E 142231B-142322B fills its frame (,B -57 ... ,B -73; ,B -67 from the word at ,X 7 of the descriptor,
  ,B -65 the double word at ,X 140) and dispatches on the subfunction with SAT 15B, SAT 16B and SAT -3 to the
  pointer words 142354B-142360B. It does not wait itself.
- PROGS 146451B (FUNCS 012, start ND-500 program) writes into the block at ,B -67: words 7-10 a double word from a
  computed address, words 11-12 the double word ,B -65, word 13 the constant 1, word 14 ,B 13; then calls through
  the pointer words 146647B (063026B) and 146650B (104236B). Which of these waits for the ND-500's answer is not
  read; 063026B saves L and goes on through more pointer words (063056B, 063112B ...).
- A search of the whole listing for a byte count of 64 found none tied to 334B: every STA ,X 13 (31 places) takes
  its value from a constant 1, 2, 4 or from a frame word, and the SAA 100B places (063534B, 073302B, 073607B,
  107414B, 107534B) are MOVEW lengths or a store to word 17. So the 64 bytes may not be set in 030-S3SM5 at all
  (GUESS, NOT VALIDATED: they could be set by the ND-500 side, from the 334B parameter description).
- Still open: the whole forwarded-call path. The static path through 030-S3SM5 has no symbols and goes through
  pointer words at every step; the lane-2 breakpoint on 5RRTWT (MP-P2-N500.NPL 132152B, +200B in L07 if the
  uniform shift of ND500-HANDLERS-OVERLAY.md holds, NOT VALIDATED for this address) and stepping the woken program
  is the faster way once a machine may run.

Fourth round (MON lane high, 2026-12-24): the guess above that the 64 bytes are set by the ND-500 side is WRONG for
the callers read. No length is passed:
- The manual's ND-500 form (334B_GetErrorMessage.yaml assembly_500) is `CALLG GetErrorMessage, 2, ErrorNo, Buffer`:
  two arguments, no length.
- G33B (nd-lang tools/image/nd500-probes/G33B.PLNC) calls MONITOR_CALL(334B, v0, bf) with bf BYTES (0:127). That goes
  through ND's Monitor Call Package (#MON_P of MON-CALL-LIB-A00, its tables dumped byte for byte in nd-lang
  src/planc/runtime/planc_monp.c): the shape byte for 334B (table at data 57CH, row 330B, fifth byte) is 16H = shape
  22, "SA, then slot 1 hands on the address of the data itself", and the way byte (table at 73CH) is 20H = way 2, a
  CALLG with the two parameters in order. So SINTRAN gets the address of ErrorNo and the address of bf(0); the
  array's 128 is taken by the package but not handed on.
So the 64 is fixed on the ND-100 side, in SINTRAN's forwarded-call path, and is still not found there.


2026-12-24, the ND-500 lane on lane 2 (new-planc docs/measurements/nd500-registers-2026-12-23.md section 31, commit
b6692072a; runs WSL ~/n500-lane/g3b and ~/n500-lane/g4; not re-run by MON lane high): RTBAK is at 132665B in L07
(SYMBOL-2-LIST; the NPL listing has 132454B), in 017-S3SMPIT's code on level 12, code from 132666B. A breakpoint
there fired on level 12 for each forwarded call with X = process description 115552B (words 053622 023337 115552 2
046204 0 132665 001430: RTRES 023337B, MFUNC = RTBAK). Stepped: RT word 13B was 0, so the path at 132676B: IOF,
bit 14 of description word 4 cleared, bit 15 of RT word 1 cleared (100007B to 000007B), then the queue code at
132707B. A breakpoint at 001072B (RTRES's word 12B, GUESS, NOT VALIDATED as a saved P) never fired. Still not
found: the code that fills ABUF and sets NRBYT; next a write watch on NRBYT (+13B) of the message whose XADPR
(+144B) is 115552B.
2026-12-24, the ND-500 lane, sections 31b and 31c (commit 372d9e03b; not re-run by MON lane high): the message is
found from process record 115552B word 7 (001430B) in message bank 050B; its word 144B is 115552B. The buffer, message
words 140B-141B (050B/022000B), held the probe's 334B output "88. 8.17'" and then zeros. A physical write watch on it
fired after a MOVEW at 001210B on level 1 with B = the saved B of RTRES (RT description 023337B), so the woken RT
program writes the buffer itself (its copy routine at 001163B-001212B, name not known). Not found: where the 64-byte
count is set (message word 13B read 0, then 177777B, never 334B).

**2026-12-28, 10033B from the ND-500 measured (MON lane high).** Lane-2 boot 727 (row MHR-LEDT2, LED-FORTRAN-A01 on
terminal type 2): LED's ND-500 334B for 10033B returned normally, and the answer's first 32 bytes were
"ERROR CODE OUTSIDE RANGE'", a 0 byte, then six spaces (the emulator log shows only 32 of the 64). 334B now answers
10033B from the ND-500 with GETXM's default text and the apostrophe; other numbers in none of GETXM's ranges, not
measured from the ND-500, still stop by name. The 0 byte and the spaces after the apostrophe are not written, as for
the other ND-500 numbers here. Test: test_mon_handlers "334B 10033B from the ND-500".
## M31 - 400B ErrorReturn: the error code is not kept (open)

SINTRAN III VSX/500 L ended the program at 400B and printed nothing (nd-lang probe G400 on lane 2,
2026-12-01); ndmonlib does the same. The manual says 400B also sets an error code that the ND-500
Monitor commands IF-ERROR-MACRO-STOP and IF-ERROR-FULL-STOP test. Its value and how those commands
see it were not measured, and no shell here runs ND-500 Monitor macros, so the code is not kept.
The ND-5000 verification system (HD00_imaged.img user N500-VERIFY-DOM) runs from such macros.

## M32 - 503B InputString on the terminal: break strategies 1 and 2 read a line, SINTRAN III took one byte and gave error 1 (closed: the probe passed the wrong parameters)

Closed 2026-12-01 (nd-lang docs/measurements/moncall-503b-432b-327b-2026-12-01.md sections 1 and
2). The probes G503T, G503U and G503V passed the buffer as a PLANC BYTES array. The Monitor Call
Package hands 503B its fourteen operands as they are, and a BYTES array is three operands (its
address and the addresses of its two bounds), so SINTRAN III took BreakStrat from data address 0
and EchoStrat from data address 377B: the one-byte reads came from those words. The error return
is the package's own: after a normal 503B it tests a word of its frame it did not set (nd-lang
docs/real-compiler-faults.md 3.20). With the buffer as one operand (probes G503X and G503Z) break
strategies 1, 2 and 7 read the whole line on lane 2, as ndmonlib does; nothing changes in ndmonlib
for them. What stays different: the typed bytes come with an even-parity bit in bit 7 on lane 2,
made by nd100x's terminal card model, and ndmonlib gives them without it (owner question). The
text below is the old entry.

nd-lang probe G503T on lane 2 (SINTRAN III VSX/500 L, 2026-12-01): 503B on device 1, MaxNo 200,
EchoStrat 0, BreakStrat 1 to 6, all 14 parameters with the eight table words 0, one line `AB,CD`
typed for each strategy. Every call echoed one typed byte and took the error return with ERRCODE 1;
the next call took the next byte. With only the first six parameters the same calls gave 40B
(an earlier run of the probe). ndmonlib reads a line for strategies 1 and 2 and stops by name for 3
to 6 and above 9. Why SINTRAN gave error 1 is not known: the next step is the same probe with
EchoStrat equal to BreakStrat, and with the strategies the ND Linker B01 uses (7 and 7, which read
whole lines there), to see which parameter makes the error. Until then strategies 1 and 2 on the
terminal answer differently from SINTRAN III.

## M33 - 321B UEAdministrator from the ND-500 with a function outside 1 to 8 (fixed 2026-12-11)

Measured on SINTRAN III VSX/500 L (nd-lang probe `tools/image/nd500-probes/G321F.PLNC`, lane 2,
2026-12-01): `MONITOR_CALL(321B, fn, user, buffer)` with fn 9, 0 and -1 takes the error return,
ERRCODE is 37777777776B (-2) every time, and the function word is not written. The ND-100 form of
the same call gives 201B in A (probe MONQH, the worker's `LDA 124` at 065470B). ndmonlib gave 174B
and wrote 174B into the function word; both were wrong. Where the -2 is made (the ND-500 monitor,
the swapper, or the 5MPM answer path) is not found. Until it is, the handler stops by name on this
case instead of returning a number nobody can explain.

Found 2026-12-02 (M42): the -2 is not SINTRAN III's. Through PLANC's MONITOR_CALL (the Monitor
Call Package) every 321B gives -2, function 1 included and also after a User Environment
log-in (probes G321G, G321H); a direct `call 37000000321B` with function 1 succeeds (G321J). The
package refuses 321B itself, as it does 432B. So what SINTRAN III does with a function outside
1 to 8 from an ND-500 program is still not measured; it needs a direct-call probe. The handler
still stops by name; its message now says this.

Measured 2026-12-11 (sintranx PLAN.md H14): nd-lang probe G321N on lane 2, a direct call (DEFINE-ENTRY UE
37000000321B P), three INTEGER READ WRITE arguments (function, user 0, a plain integer 333): functions 9, 10,
100, 1000 and -1 took the normal return (no error exit) with 174B as the routine value (W1) and wrote none of
the arguments (nd-lang docs/measurements/moncall-321b-nd500-outside-2026-12-11.md). Built: a function above 8
answers so (test test_321B_nd500_function_outside; 5 checks failed before). Still open: function 0 gave 153B
in W1 the same way, with a plain integer where function 1 and 2 take a descriptor; 153B is also what the area
in place of a descriptor gave (G321L), so the third argument may decide it. Measured the same day with a
descriptor (nd-lang probe G321P, counts 48 and 0): the normal return with 201B in W1 and the area not written,
the 201B of the ND-100 worker; built (the 153B of a bad descriptor is not detected, as M42 says for functions 1
and 2). M33 is closed.

## M34 - Terminal break test in 8-bit mode for a byte with bit 7 set: not the carved rule (fixed)

`mon_break_test` broke on a byte with bit 7 set in 8-bit mode (336B function 12B) when bit 7 of
the user break table was set. The carve says otherwise, read again on 2026-12-01 with the NPL
source of the same routines (XC-P2-1, same addresses): word -45B is TINFO, bit 5 is 58BIT and
bit 6 is 5UMOD (L07 SYMBOL-1-LIST). TBREAK (060-S3SECOM 026111B to 026134B): with 58BIT set and
bit 7 of the byte set, a byte without 5UMOD is refused (BRECHOFL bit 15, no break); with 5UMOD it
breaks when the terminal has a break table, and goes on to the normal tests when it has none.
TECHO (026037B) does not echo such a byte. GETBIT (026013B) clears bit 7 before any table lookup.
58BIT is set at restart from the terminal interface's character length, and for TAD and MBNIU
lines; 336B function 12B does not set it: on lane 2 after 336B function 12B the comma came as
254B and did not break on a user table with bit 7 set (nd-lang probe G503Z). An earlier reading
of this entry had bits 5 and 6 the other way round. Fixed: `mon_terminal_char_step` takes the
8-bit paths on TINFO (`MonTermFlags.tinfo`), the table tests clear bit 7, and the eight_bit_io
argument of `mon_break_test`, `mon_echo_test` and `mon_terminal_char_step` no longer changes
the answer (still passed by 503B and 310B; removing it changes their calls). Nothing sets
TINFO; who sets 5UMOD is not carved.

## M35 - 1B on the terminal returns a byte before a break character is typed (fixed, two wake-ups open)

Measured on SINTRAN III VSX/500 L (nd-lang probe G503K case K3, lane 2, 2026-12-01): after a 503B
with break strategy 1, a 1B from the ND-500 program did not return when E was typed; it returned E
(305B) only after F, G and RETURN (a break character) were typed. ndmonlib's 1B returns as soon as
one byte is there.

Carved 2026-12-01 (017-S3SMPIT 055227B to 055276B, the terminal input driver; NPL
MP-P2-TERM-DRIV names the same steps): after storing a character the driver restarts the waiting
program (TSTBACK) only when the character breaks (BRECHOFL bit 1), or when fewer than 20B places
are free in the input buffer (CFREE, datafield +20B), or when DFLAG bit 8 is set; otherwise
nobody is woken. Measured on lane 2 with nd-lang probes G001B and G001C and G503K again
(moncall-503b-432b-327b-2026-12-01.md section 13): with BRK1 a 1B that starts with E already
typed returns E at once (G001B B2); a 1B that starts with the buffer empty does not return on
E or G (G001B B4, G001C C2 to C4, G503K K3 again) and returns the byte when RETURN is typed; after
ctrl-O it returns ctrl-O when the next character comes (G001B B6, the BRK1 rule); with BRK0 it
returns at once (G001B B8). No 4B is needed for the wait (G001C C2). So the rule: 1B waits only
when the buffer is empty, and then until a break character (or the two other wake-ups) is typed.
Built 2026-12-01: 1B marks the call that found the buffer empty (`mon_console_read_wait_mark`,
by the address of its monitor call); when the same call comes back it looks at the bytes
waiting without taking them (`mon_console_line_waiting`, through the console's peek_waiting
and the driver step on a copy of the terminal's words) and waits on until one of them breaks.
The mark is cleared when 1B returns, when the console changes and at the end of a program. 1B
now also echoes through the driver step (BEL for a dropped character), as 21B, 310B and 503B
do. Tests: test_mon_handlers "M35", nd100x test_ndmon_shell 310B. Still open: a console
without peek_waiting (the nd500x MODE console, test consoles) reads at once as before; the
DFLAG bit 8 wake-up is not built: bit 8 is 5XOFF ("send XOFF next"), set by XONCHECK
(MP-P2-TERM-DRIV, 40.5) when fewer than 20B places are free on a terminal with XON/XOFF
(DFLAG 5RDEVICE) and cleared by OXONCHECK when the XOFF has gone out; the driver wakes the
reader on it (055066B ff.) so the buffer is emptied after an XOFF. Who calls XONCHECK, and
whether the lane-2 terminal has XON/XOFF, is not measured. The CFREE wake-up was built
2026-12-23: measured on lane 2 with nd-lang probes M35F and M35G (4B strategy 1, an empty
wait, then letters ten at a time, no break character), the 1B returned A when the sixth ten
were typed, and the rest stayed in the buffer for the command processor. With the 72 places
of terminal 1 the driver's CFREE < 20B is the 57th byte held; mon_console_line_waiting now
wakes there (test_mon_handlers "CFREE"). Seen in the same probes: 66B answered 0 with bytes
still waiting, see M199. See also M36: the echo comes when a byte is read, not when
it is typed.

## M36 - Typed characters are echoed when a call reads them, not when they are typed (fixed 2026-12-01, two parts open)

SINTRAN III echoes a character in the terminal input driver when it comes in (017-S3SMPIT
055227B, BRECHOFL bit 0), whether or not a program is reading, with the echo table in force at
that moment. ndmonlib echoed in the read calls (1B, 21B, 310B, 503B), when the byte was taken
from the console: while a call waited for a whole line nothing typed was shown until the line
was complete, and bytes typed ahead were echoed with the tables of the call that read them.

Now: the terminal input buffer of the session (MonSession `tin_*`, `src/support/mon_terminal_input.c`).
A console whose bytes are typed (the new ConsoleIO member `is_typed`: the stdio console on a
terminal, the queued console) has every byte it holds put through the driver step
(mon_terminal_take_own_char: echo, the drop with BEL, the break bit) at every monitor call, at
every ESCAPE poll of the host's run loop (mon_console_poll_user_break, every 4000H instructions
in nd500x) and in every read; the byte is stored with its break bit. 1B, 21B, 310B, 503B, 50B
(X 0), 13B, 313B, 66B and the whole-line waits take from it or count it. A script console (a pipe,
a file, a MODE file: `is_typed` NULL) gives a byte when a read takes it, and the same step is done
then, as before. An escape character is left in the console for the ESCAPE poll.
Tests: `test_inbyte_1B_waits_for_break_M35` (E, F, G echoed while the 1B waits; watched failing first).

Still open:
- nd500x's telnet console has no `is_typed` yet, so telnet input is still stepped when read
  (nd500x change, reported). nd500x's own command-line reader reads the console itself; bytes
  typed ahead during a program are in this buffer, echoed, and mon_console_take_pushback /
  mon_console_take_readahead hand them over first (the shell may echo them a second time: not checked).
- 511B DVIO with its own strategies: settled 2026-12-23 by carve, no change needed. On a terminal
  511B already sets the terminal's tables first and reads with the break bit stored when the
  byte came in, as 503B does. The L bytes (026-S3IMPIT): 511B jumps at 141226B through 141237B
  into XNINS 141277B, the body NINST (503B) falls into, which sets BRKTA at 141360B. Not measured:
  PLANC's Monitor Call Package refuses 511B (probe G511T, lane 2, 2026-12-23, the error return at
  once), and lane 2 has no ND-500 assembler. On a device that is not a terminal, the call's own
  strategy is tested on the byte, which is not carved. The break bit of a byte typed before a 503B changed the
  tables is the one set when it came in (as the driver does it; not measured for 313B's count).
- 50B X 0: RETURN echoed as CR, see M38 (fixed).

## M38 - 50B X 0: is the RETURN of the file name echoed? (fixed 2026-12-01: yes, the test was wrong)

The test expected no echo of RETURN, from the MONQY note "RETURN is not echoed". That note was
read off the rendered screen. The raw console bytes of lane 2 (SINTRAN III VSX/500 L on nd100x,
nd-lang probe MONQY, nd-session session.log, 2026-12-01) are `1:PMONQY` 015B ` S 000101 ...` and,
with ctrl-A, `1:PMONQX` 001B `Y` 015B ` S 000101 ...`: RETURN is echoed as a bare CR (no LF), so
the result line that follows overwrites the typed name on the screen.

The carve agrees (L07, 006-S3FS, load base 026000B, nd100-dis on the byte-swapped carve, names
from FILSYS-SYMBOLS / SYMBOL-1-LIST): MCTAB[50B] = OPFIL 103034B; with X 0 (`LDX ,B 0; JXZ` at
103072B) it calls STRNG 041413B, which reads each byte through SINBT 031000B. SINBT puts FGET
102517B into CSTAR 004204B and starts CALLP 032201B on level 4: the file system's ordinary byte
read on device TTNO (144031B), the same terminal driver input path as any read, with the
terminal's own echo table. STRNG sets no echo or break table. STRNG stores an apostrophe at
RETURN (015B) and prints nothing itself. With the default table ECH0 (echoes everything but DEL)
the driver echoes RETURN. ndmonlib does that since M36 through the shared input buffer, so no
code changed: the test now expects `m50n-a` 015B and `M50N-X` 001B `A` 015B. Not resolved: the
STRNG ctrl-A branch at 041447B..041453B (SOUTB with 136B) is not taken on lane 2 (no `^` was
printed); why was not followed.

Measured on lane 2 on 2026-12-14 (nd-lang probes ESPLB, ESPLE, ESPLF, `tools/image/nd100-probes/`, `docs/measurements/core-round29-2026-12-14.md` section 3): a 1-bank background program that gives MON 33B AltPageTable (A 240B) and then 323B SegmentNo 0 with area 1 (0, 47B) stops with `ERROR 15 AT 12; ILLEGAL SEGMENT NUMBER`, `SEGMENT NO.: 0`, whether area 2 is (144B, 2) or (0, 0). The same 323B without the MON 33B before it is answered at P+1 (probe ESPLA). So the limit CCHLIMS gets in T depends on the page table the program has switched to. ndmonlib answers the call at P+1 in both cases (sintranx ran PESPLE on with no error). Not built: where SPLRE takes T from is not carved.

## M46 - LIST-FILES, COPY-FILE and program names at the prompt: what is not measured (open)

Built 2026-12-02 from what SINTRAN III VSX/500 L printed at the @ prompt on lane 2, logged in
as LANE2 (nd-lang `docs/measurements/sintran-commands-2026-12-02.md`): `mon_command_list_files`,
`mon_command_copy_file`, `mon_command_program`, `mon_command_prompt_ambiguous`
(`src/support/mon_command.c`, the file work in `mon_file_table.c`). These cases were not
measured and stop by name (MON_COMMAND_NOT_SUPPORTED with the reason), never a guessed answer:

- LIST-FILES to an output file other than TERMINAL (only a name that is no file was seen: NO
  SUCH FILE NAME), a third parameter other than in `,,`, lower case, other characters, a version
  other than ;1, a shortened user name that fits several users.
- LIST-FILES leaves out another user's files the logged-in user may not read. This is an
  inference from one case: (RONNY),TERMINAL printed nothing as LANE2, and COPY-FILE of
  (RONNY)TEST:SYMB gave NOT READ ACCESS. A user with friend access was not tried.
- COPY-FILE with both names refused (which one SINTRAN III names), onto another user's file that
  is there, a file onto itself, an open file, a quote in the source, a new file with a version;
  a source or destination named without a user that is not in the own user but is in SYSTEM.
  A file written over keeps its page count in the side file; the pages SINTRAN III gives an
  indexed file as it grows are not modelled.
- A program name: a :BPUN found without its type (ZZ with ZZ:PROG ran the :PROG; a :BPUN alone
  was not tried), a name that fits a :PROG of the own user and one of SYSTEM, a shortened name
  that fits several files of SYSTEM or of a named user, a named user that is not there, a version.
- WHO-IS-ON, ENTER and LOGOUT are built since 2026-12-02 (M55); the cut and the questions too (M57).

## M50 - COPY-FILE onto an empty file made by a program stopped by name (fixed 2026-12-02)

An empty file opened for writing and closed gets `"ndfs.parity": true` (docs/parity.md, RetroIO's
rule: an empty file is even throughout). COPY-FILE of a raw file onto it stopped with "ndfs.parity
differs". The cause: mon_file_copy kept the destination's flag, though COPY-FILE replaces all of the
destination's bytes.

## M49 - test_file_table left its folder behind (open)

Each run left /tmp/ndmon-file-table-test-<pid> with an empty SYSTEM folder in it (183 of them on
2026-12-02): the test's teardown removed TESTUSER and four named files, and the rmdir of the root
then failed unseen. The teardown now removes the folder and all in it and checks that it is gone.

## M51 - File dates and the clock: the faults of the date analysis (fixed 2026-12-02, parts open)

From nd-lang `docs/analysis-sintran-dates.md` (what SINTRAN III does, measured on lane 2) and the
owner's decisions in its section 6. The numbers are those of its section 2.

| Fault | Before | Now |
|---|---|---|
| 1 | a host file older than 2012 got a date below 1982; 1979 and older wrapped to 2000-2013 | 1 January 1982, 00.00.00; the true host time is kept beside |
| 2 | 29 February packed into a year with none | the 28th |
| 3, 4 | the shift was today's: 40 years on 29 February 2028 and from 2031 | 30 years, fixed, on past 2000 |
| 6 | an edit on the host was not seen on a file with stored dates | a host time later than the one kept counts as a write at the next open, and mon_file_info shows it before |
| 7 | created was the host's inode change time, and moved | stored at the first open from the modification time; never moves |
| M48 | 41B gave a hand-placed file the host's times and an open count of 1 | stored at its first open: created and written from the host, read 0, count 0, then the open counts |

One function pair does it all (`mon_date_host_to_sintran`, `mon_date_sintran_to_host`, mon_clock.h).
The true host times are `ndfs.host_created` and `ndfs.host_written` in the side file (Unix seconds).
Tests: `test_dates` (new), `test_file_info` (16 checks failed first), `test_calling` (113B).

Open:
- Fault 5: files off a pack with 1998 dates are newer than today until the host's 2028. The decision
  keeps a pack's dates as they are.
- Fault 8, 10: the true year cannot be got back from a SINTRAN date alone (the side file keeps it), and
  the day of the week of a shifted date is not the host's.
- The limit: a file date from SINTRAN's 2014 (the host's 2044) is held as 1950 on, as SINTRAN III does.
- A host clock before 2012 stands at 1 January 1982.
- A pinned clock (ND500X_PIN_CLOCK) is SINTRAN's date as it is, not moved; before, a pinned instant
  outside 1982 to 2000 was moved by decades. The instant in use, 1990-01-01 12:00:00 UTC, gives what
  it gave.
- The open of a file in a folder that cannot be written stops (the keys cannot be stored). Before, only a
  file that had the keys did.
- "A program has it open for writing" looks at the served session's files only: another session's
  write may be counted as an edit on the host, and the written date becomes the time of that write.
- A program stopped without its files closed (a crash of the emulator) leaves a later host time: the next open
  counts it as a write.
- Files written by the front ends past the open-file table (a shell's own commands) are seen as
  edits on the host, or get their keys at the first open.
- A copy to a file system that rounds times up (FAT, 2 seconds) can be seen as an edit. Not tried on
  such a file system; the test cuts the time down to 2 seconds with utimensat.
- 111B SetClock is an unfinished stub and returns an error (as before). 262B gives a constant date.

## M48 - mon_file_info and the file dates: what is not kept (open)

Built 2026-12-02 from FILE-STATISTICS on lane 2 (nd-lang
`docs/measurements/sintran-commands-2026-12-02.md` section 5): `mon_file_info`, and the creation
date, the dates last opened for read and write and the open count in the side file, written at a
create, a quoted open and COPY-FILE and kept by every open. Open:

- (Files put into the host folder by hand: see M51, fixed 2026-12-02. A file with some of the keys
  but no open count, as ndtool takes it off a pack, keeps an unknown count; 41B gives 1 for it.)
- The pages of an indexed file are not kept (SINTRAN III keeps 3 PAGES for a file of 5000 bytes set
  to 0 bytes by an open with W; a file with holes has fewer pages than its bytes fill). Only a
  contiguous file's pages are given. Since 2026-12-21 also 0 pages for a file made here with no page, while the side file's
  ndmon.no_page_yet is true (cleared by the first open for write and by an edit on the host) and it holds 0 bytes
  (M178: FILE-STATISTICS of a new file that was opened for read).
- A program load is an open for read in SINTRAN III. Measured 2026-12-09 on lane 2 as SYSTEM with 215B
  before and after each load (nd-lang probes MONWI and MONWK, command files PLE1 to PLE3,
  `docs/measurements/program-load-object-entry-2026-12-09.md`): a :PROG started by its name, as
  NAME:PROG, by RECOVER and by PLACE-PROGRAM, and a :BPUN started as NAME:BPUN, each added 1 to the open
  count (entry word 19) and set the last-read date (words 22-23) to the clock's time; nothing else in the
  entry changed, and the count was already 1 up while the program ran. **Built 2026-12-09:**
  `mon_command_program` counts a :PROG or :BPUN it hands to the caller to load
  (`mon_file_program_loaded`, through the same side-file keys as an open), so `mon_file_info`, 41B, 215B
  and the file server's walk entry give a program file's count and read date. **Domains and reentrant
  segments, measured and built 2026-12-09** (nd-lang probes MONWL and MONWM, command file DLE1,
  `docs/measurements/domain-load-object-entry-2026-12-09.md`): ND PHELLO, ND HELLO and ND
  AUTOMAKE-500-C00 each added 1 to their :DOM's count, set its last-read date and set bit 0 of entry word
  0, which stayed set after other domains ran; the old-format ND LED-B03 did the same to LED-B03:PSEG and
  :DSEG and counted DESCRIPTION-FILE:DESC (word 0 unchanged); DUMP-PROGRAM-REENTRANT and
  LOAD-REENTRANT-SEGMENT each added 1 to their :PROG's count with a read date, and starting the subsystem
  left the :PROG alone. `mon_config_set_domain` (nd500x places every domain through it) now calls
  `mon_file_domain_loaded`, and the walk entry sets word 0 bit 0 on a file placed since the process
  started; the two reentrant commands already counted through their open of the :PROG (tests
  command_files domain_load_counts, command_line segments). **:LINK, measured and built 2026-12-27** (MON lane
  high, lane-2 boot 458, new-planc row `lane2-commands/MHR29B.cmds` on NLL.IMG; the pack saved after LOGOUT, WSL
  `~/mlow-keep/b458-pack/ND5000.IMG.gz`, object entries read with the ndfs Python library): COPY-DOMAIN made
  COBOL-85-K01:LINK and the linkage loader made HI-B:LINK, each with 1 open; after ND COBOL-85-K01 (COMPILE HI)
  and ND HI-B (printed HI) ran, both :LINK files still had 1 open and the dates of their making, while their
  :PSEG and :DSEG went 1 up with later read dates (COBOL-85-K01 2 and 2, HI-B 2 and 3). So placing and running a
  domain does not open its :LINK; ndmonlib's domain placing (mon_file_domain_loaded) and nd500x's do not read it
  either, and a :LINK's count is now its real opens, as for any file (test command_files domain_load_counts;
  the IN-NLL-XX-H02 install stopped at 215B of (DOMAIN-USER)SCRATCH-SEG-01:LINK on sintranx m22). Not
  explained: (DOMAIN-USER)LINKAGE-LOAD-H02:PSEG went from 4 opens (NLL.IMG) to 5 in that boot, although ND
  LINKAGE-LOADER was started twice. Open: when SINTRAN III clears word 0 bit 0 (log-out, a new boot) and what it means were not
  measured, so ndmonlib keeps it for the life of the process; a domain run more than once was not
  measured (each place counts 1). A program started by a host command line, not from @, is not counted; a load the caller then refuses (bad format) is counted, as what SINTRAN III does
  there was not measured; a file typed with another type (a :C) and a :SNX are not counted; RECOVER and
  PLACE-PROGRAM as commands of their own are not built here. Other host reads past the open-file table
  (a shell's own file commands) are not counted and not seen.
- Access codes 10B and 11B (measured 2026-12-02, nd-lang probe G50V, ND-500): SINTRAN III gives error
  1001B on an indexed file, after the open was counted and dated; on a contiguous file it opens it,
  and 41B on a file open with 11B gives 132B. ndmonlib opens the file in all cases and gives 41B's
  answer. The stamps are SINTRAN's. From an ND-100 program 10B and 11B were not measured.
- An open after 65535 was not measured: it stops by name.
- "Open for writing" (the byte count is then not known) looks at the served session's files only.
- Versions: SINTRAN III has NAME:TYPE;2 as a file of its own (an object index of its own,
  CREATE-NEW-VERSION); the host keeps one version, always ;1.
- 41B gives the kept dates, count, access word, indexes and contiguous pages (nd-lang probe G50V).
  What remains: the device word (byte 30) and the disc address (byte 60) are 0; on an indexed file
  the bytes rounded up are given as pages, wrong for a file with holes or one made shorter, and the
  pages of a file being written are those from before. Not stopped by name, because COBOL-85-K01,
  ND-Ada, NC and CC-100-A call 41B on their source files. A scratch file has no side file: its dates
  are the host's change, read and write times, 30 years back, and its count is 1.
- FILE-STATISTICS is not built as a command: it prints the file kind (INDEXED FILE, CONTIGUOUS FILE,
  or nothing for a file made with 0 pages and never opened), which ndmonlib does not keep.
- The object index is the one LIST-FILES gives: USERS.JSON hands it out, not the disc slot.

## M47 - 65B ErrorMessage and 334B GetErrorMessage for numbers above 377B: a few numbers only (open)

Built 2026-12-02 from lane 2 (nd-lang probes G65A to G65F, G33D, G33E, nd-lang
docs/measurements/sintranx-stops-2026-12-02.md): 65B for 0, 1, 56B, 177777B, 7644B and -1 from an
ND-500 program; 334B for 401B, 1000B, 1001B, 4000B, 7643B, 7644B, 7645B, 10000B. Every other number
above 377B (65B) or 400B (334B) stops by name. 7600B + the trap number is the ND-500 trap table;
the other trap texts were not asked for. 65B prints seven spaces after "trap:" and 334B gives three:
why is not known. The report "ERROR * 15B:35B ..." that SINTRAN prints on the console after 65B is
not written by ndmonlib. From an ND-100 program 65B was measured for 56B, 0 and 177777B; 7644B from
one is an inference (one SINTRAN routine).

Update 2026-12-11 (sintranx PLAN.md H11): 64B from an ND-100 program measured on lane 2 for every code
400B to 1100B and 7600B to 7777B and every 100B step to 177700B (nd-lang probes MONRF, MONRG; nd-lang
docs/measurements/moncall-64b-65b-codes-above-377b-2026-12-11.md), and 65B for 127252B (MONRE). SINTRAN
prints ND-500, Octobus, microprogram and trap texts for some codes and an empty text for others; the texts
are in metadata/sintran_error_texts_high.txt and 64B and 65B print them (the same ERMSG/QERMS worker). 64B
printed an empty text for every code above 377B before; that was wrong (1000B has a text). Still open:
every code not in that file stops 64B and 65B by name. At 1101B SINTRAN stopped MONRG with ERROR 14
OUTSIDE SEGMENT BOUNDS: its lookup reads past its tables, so the remaining codes need SINTRAN's message
tables read from the carve (or a sweep that starts each code in its own program) before they can be
built. 334B is unchanged.

Update 2026-12-11 (later; sintranx PLAN.md H14): 334B from an ND-100 program measured on lane 2 for every
number of metadata/sintran_error_texts_high.txt and 1101B, 1102B, 1777B, 7577B, 77777B (nd-lang probes MON3H,
MON3I; nd-lang docs/measurements/moncall-334b-above-377b-nd100-2026-12-11.md). The bytes SINTRAN wrote are
in metadata/sintran_334b_texts_high.txt and the ND-100 form of 334B writes them (test
test_334B_nd100_above_377B; 1198 of 1462 numbers were wrong before, the rest gave ERROR CODE OUTSIDE RANGE
already). Not the 64B rule: 1100B and 1200B to 1700B give ERROR CODE OUTSIDE RANGE although 64B prints a
text, 2200B gives ND-500(0) error: where 64B prints Microprogram error:, and a text longer than 63 bytes is
cut at 64 with no apostrophe. Still open: 7600B to 7604B (SINTRAN wrote ND-500(0) trap:, three blanks, then
bytes of its own memory and no apostrophe; they stop by name), every number not in the file, and 334B from
the ND-500 above 400B (only the numbers listed in the handler; the ND-100 file is not used for it, not
measured).


## M118 - 221B CreateFile with a start page and a page count: needs an ND disc image (open for images, 2026-12-11)

Measured on lane 2 with nd-lang probe MONRJ (nd-lang docs/measurements/moncall-244b-260b-221b-nd100-2026-12-11.md):
start pages 1, 5, 100000B, 177777B and A 1 D 0 gave 072B SPACE ALREADY ALLOCATED, A 177777B D 177777B gave
100B OUTSIDE DEVICE LIMITS, start 60000B with 2 pages made the file, and 60000B again 072B. The answer
depends on which pages of the pack are free.

Owner's decision 2026-12-11: on a SINTRAN root that is a PC folder the call is refused by name, the text
naming the reason (placing a file at a chosen page needs an ND disc image); on a mounted ND disc image it
uses the image's page map through the NDFS library, with SINTRAN's answers 072B, 100B or the file made.

Built: the folder refusal, in create_file (mon_221B_CreateFile.c), for the ND-500 and the ND-100 entries.
Before it the ND-500 entry made the file and ignored the start address; the ND-100 entry stopped with a
text that named no way out. Test: test_mon_handlers, two checks (M118) failed before, pass now.

Open: ndmonlib reads no NDFS disc images at all (no norskdata-ndfs in the build, every file goes through
the host folder layer), so the image part waits for that; it is a todo in sintranx PLAN.md.

## M45 - 323B SegmentOverlay from an ND-100 program: built as measured; an area page with no segment page and the rest of a page never written open (open)

What SINTRAN III does (SPLRE 071066B, NDInsight `SINTRAN/NPL-SOURCE/NPL/RP-P2-SEGADM.NPL`; measured
on lane 2 with nd-lang probe MONSO and in PLANC-100-A-I01, nd-lang
`docs/measurements/nd100-compilers-shell-2026-11-30.md` section 22): checks each area (CCHLIMS),
writes the program's swap copy back when SegmentNo and RSEGM are both 0, fills or marks the
program's page-owner table entry and bitmap, moves the pages of a new reentrant segment off the
background segment, and stores SegmentNo in RSEGM. Back at P+1 with A T X as loaded.

What ndmonlib does: SegmentNo 0, RSEGM 0, both areas inside pages 0..200B: RSEGM set to 0, P+1.
SegmentNo 0, RSEGM 0: the program's swap copy is written (SPLRE WSEGX 071134B; host hook
nd100_swap_write). A segment LOAD-REENTRANT-SEGMENT or DUMP-PROGRAM-REENTRANT made, RSEGM 0: the area
pages (only those) point at the segment's own pages (SEGMENTS/<n>.SEG), call page p at LOGPA p+100B,
the upper word SGSTA AND 073777B (060000B: read and run, no write; REPT), RSEGM set, P+1. SegmentNo 0
with RSEGM not 0: the area pages of that overlay get the swap copy back (hook nd100_page_back).
Measured on lane 2 with nd-lang probe MONSO2 (DS1D over pages 60B-67B: the area word reads DS1D, a
DS1D page outside the areas keeps the program's word, and after 323B 0 the area word is the value
from before the first 323B, not the one written after it).
A segment over another one (SegmentNo not 0, RSEGM not 0): the pages of the old areas that are not in
the new areas get the swap copy back, the new area pages point at the new segment's own pages, RSEGM
set, P+1. Measured on lane 2 with nd-lang probes MONSO5 and MONSO7
(`docs/measurements/reentrant-segments-over-another-2026-12-09.md`): DSD over DS1D's pages reads
DSD's own words, the copy a write made of DS1D's page is gone, DS1D again reads DS1D's own words,
and a page left by the new areas reads the swap copy.
With no swap copy written (nd-lang five-page probes MONSV, MONSW, MONSX, as subsystems and as files,
`docs/measurements/reentrant-subsystem-start-2026-12-09.md` section 7): back to 0 or a segment over
another one, a page that leaves the areas read words no one in the run wrote (011546B, 044602B,
172761B, 050055B in pages 1 to 4, the same in every program; where they come from is not measured); a page the
program has its own copy of kept it. Such a page's entry is now "not in memory" (WPM, RPM, FPM 0):
the program stops on a page fault only if it touches it. Those words are the terminal's background segment on the
disc, the swap copy the last program there wrote (measured 2026-12-22, BUGS M139). The same segment over other areas acts as a
segment over another one (MONSV cases 4 and 5: the page coming in reads the segment's word, the copy
written there gone).
The same segment over other areas with a page in both that the program has its own copy of (nd-lang probe
MONSQ case 4, as a subsystem and as a file, `docs/measurements/reentrant-subsystem-other-segment-2026-12-11.md`
section 2): the page reads the segment's word, the copy gone; built 2026-12-11.
These stop by name:
- an area page the segment has no page for: measured 2026-12-22 (nd-lang probe M2SP, lane2-commands/M2SP.cmds): 111
  written into page 72B, 323B 0 (the swap copy), 222 written, DS1D (pages 0-67B) over pages 60B-77B: page 72B read
  111, the swap copy, and the program went on; back to 0 it read 111 again. Built: over no segment with a swap copy
  written, such a page gets the swap copy back (nd100_page_back); with none written it stays the program's page
  (MONST as a file). No longer stopped; listed here for the record;
- a host without ND-100 page tables (the ND-500 has no 323B);
- the loader buffer before the first load after a start (mon_segments.h): a load whose page tail
  needs it stops;
- an area with a carry, a first page above 200B or an end above 200B: SINTRAN III prints "ERROR 15
  AT <P>; ILLEGAL SEGMENT NUMBER" and "SEGMENT NO.: <n>" and stops the program (MONSO case 6, area 1;
  ESPLI, ESPLJ). The shells stop with their own text instead. CCHLIMS is carved in the L07 binary
  (025-S3IRPIT 071027B-071037B): T is LDT 25, word 071057B = 000200B, not the caller's T as the NPL
  source reads; built 2026-12-14 for both areas (area 2 not measured on lane 2).

After MON 33B (built 2026-12-14; nd-lang docs/measurements/core-round30-2026-12-14.md section 1): SINTRAN
III reads the parameter list through the alternative page table. GET6 (L07 resident 000360B) sets the
level's PCR from the program's ACTPRI (TRR PCR, 000406B); the 6-word fetch at 000645B-000673B is LDA I ,B n
with status bit 0 set (BSET ONE SSPTM, cleared only around each STA into the working field). A 1-bank
program's page table 2 holds other words (ESPLG read 000001B 000003B 000002B 000470B 0 000122B at its list),
so ESPLE and ESPLF got ERROR 15; with the list copied there (ESPLH) the call came back at P+1, and a count
or first page of 201B only behind page table 2 (ESPLI, ESPLJ) gave ERROR 15 AT 25. ndmonlib reads loc: list
int16 parameters through MonNd100.read_list_word (mon_calling.h); nd100x sets it to a read with status bit
0 set. Not carved, so not changed: how the area parameters, strings and OUT words of other calls are
reached (the list entry of an area is still read with read_word).
- D at the return is the caller's D, as ndmonlib leaves it (settled 2026-12-27). The "000116B" MONSO printed is not D:
  at NRM the probe does `SAA 116` ("N") and then `STD RD`, which stores A in RD and D in RT, and `STT RT` then writes
  T over that. So MONSO's D column is the letter N, and D itself was never printed. Lane 2 boot 516 (row MHR43B,
  WSL ~/mlow-keep/b516-emulator.err) logs `[GRET 323B] P+1 A=000140 D=001111 T=002222 X=003333`. The debugger, on page
  table 8 where SPLRE runs, read D 001111B at SPLRE 071066B; SPLRE itself never writes the saved D (ZDREG). That fits
  PLANC-100-A-I01 getting its D (23B) back.

## M44 - The terminal's scratch file: what is not measured (open)

What SINTRAN III does (lane 2, terminal 1, nd-lang probe MONSC and @LIST-OPEN-FILES,
`docs/measurements/nd100-compilers-shell-2026-11-30.md` section 21): file 100B is
(PACK-ONE:SCRATCH)SCRATCH01:DATA for LANE2 and for SYSTEM; its content lasts between the
programs of a log-in; after the log-out of a log-in that wrote it, the next log-in reads 0 from
it; a log-in that did not write it leaves it.

What ndmonlib does since this entry: the session's terminal scratch file (SCRATCHnn by terminal
number) is opened as 100B as it is, closed at a program's end, never deleted; mon_session_logout
sets every byte to 0, length kept, when the log-in wrote it. The shells' log-out is the end of the
shell process (atexit); nd500x's LOGOUT command calls it too.

Not known, so not modelled:
- The length: 62B gave 69632 bytes (34 pages) before the first log-out and 71680 (35 pages) after
  it, both times after; the page more is not explained and ndmonlib keeps the length as it was.
- Whether SINTRAN III writes zeros at the log-out or gives the file new empty pages; reads see 0
  either way. That "the log-in wrote it" is the condition is inference from two log-ins.
- The name for a terminal other than 1 (SCRATCHnn by terminal number is inference from the names
  on the pack, SCRATCH01..SCRATCH09).
- A program that closes 100B itself (43B 100B), measured 2026-12-24 (MON lane low's boot 1, nd-lang
  tools/image/lane2-commands/MLB1.cmds, probe MSCL; transcript in WSL ~/mlow-b1/run): 43B gave the skip
  return, 62B on 100B then 132B, and 100B stayed closed for the rest of the log-in (the next program got
  132B, RT-LOADER answered "NO SCRATCH FILE OPENED WITH FILE NO. 100" and left). A new log-in opened it
  again. ndmonlib does the same since this note (MonSession.scratch_closed_by_program, set by 43B on the
  terminal's scratch file, cleared at the log-out; mon_ensure_scratch_file opens nothing while it is set).
- Opened once per log-in, not per program: FILE-STATISTICS of SCRATCH01 gave OPENED 145, 146, 147, 148
  TIMES, one more at each log-in and the same across the programs of one log-in. ndmonlib closes it at
  each program's end and opens it again at the next one's start; only the open count can tell, and it is
  not kept the same way (not built).

## M43 - 27B GetRTDescr: the words of the RT description the core does not keep are left as they were (open)

What SINTRAN III does (carved from RDSC 037404B in 016-S3SRPIT of L07, measured on lane 2 with
probe MONRA and in PLANC-100-A-I01; nd-lang `docs/measurements/nd100-compilers-shell-2026-11-30.md`
section 16): 27B copies words 0..22 of the caller's buffer from the internal RT description of
the program's RT program (BAK01 for a background program on terminal 1), A = the devices
connected to it with 106B, D = 000116B.

What ndmonlib does since this entry: the core keeps BAK01's RT description in MonSystem
(`mon_session.h`); 27B copies from it each word whose source is kept, and leaves every other word
of the buffer as the caller had it. Kept: RSEGM (0, the shells load no reentrant segment), the
constant word 21, and A (0: 106B is not built, so no device is connected). PLANC-100-A-I01 and
-B-I01 read only A and word 20 (RSEGM).

Not kept, so 27B leaves the word (each with its lane-2 value in PLANC-100-A-I01's run):
- word 0 TLINK (0), 2..3 DTIM1/2 (0, 003770B: a time that changes per run), 4..5 DTIN1/2 (0);
- word 1 STATU/INIPR/PRITY (001055B) and word 18 ACTPR with STATU bits (100016B);
- word 6 STADR (042105B) and word 7 SEGM1/2 (000403B): BAK01's, the same for two different
  programs (MONRA, PLANC-100-A-I01), so not the loader's start address and segments;
- words 8..15 the register block: SINTRAN III writes it when it takes BAK01 off the CPU, not at a
  monitor call (the same in two calls with other registers); the shells never take a program off
  the CPU;
- word 16 WLINK (014567B), 17 ACT1S/2S (000401B), 19 BRESL (042312B), 22 RTDLG (050260B): links
  and addresses in SINTRAN III's memory.
- D: 116B on lane 2, where from not carved; ndmonlib leaves D.

No SINTRAN III code that zeroes these words when a program starts was found, so none is given 0.
A program that reads one of them gets what its buffer held. What is needed to close each: the
STATU/ACTPR bits of a background program (carve the command processor's start of a program); the
time words once a time queue exists; the register block once a program can be taken off the CPU.
Also open: RT addresses other than the terminals' background programs stop by name (SINTRAN III
gives -1 in A for an invalid one, but cannot be told apart from the RT programs not kept).

- 2026-12-22 (q27, WSL `~/laneB-keep/q27/RESULT.txt`): STATUS 000007B, INIPR and ACTPR 045616B of an active
  BAKnn are kept, so U18 is written (100016B, as lane B's NFS-PLACE 27B on terminal 39 gave; NFS-PLACE tests its
  sign). Still not kept: PRITY (U1 needs it; BAK01 had 055B while active, the slicer's own priority word is kept
  apart), the links, the times, STADR, SEGM, BRESL, the windows and RTDLG.

## M42 - 321B functions 1 and 2 from an ND-500 program did nothing (fixed 2026-12-02, parts open)

**2026-12-28, function 7 in an ND-100 program started after an ND-500 program that ended with EXIT (MON lane high).**
Measured on lane 2, boot 743 (new-planc row MHR-U7N6, NLL.IMG as SYSTEM; WSL ~/mlow-keep/b743-transcript.txt and
b743-dbg.txt). PLANC-100-A-I01 alone, then ND LED-FORTRAN-A01 and its EXIT ("<Exit LED Editor>", @), then
PLANC-100-A-I01 again. At the stop after the 321B at 177226B with A == 7:
- run 1 (alone): the skip return, A=7 D=11 T=0 X=010036 B=010264 L=177253;
- run 2 (after LED): the same skip return and the same registers.
sintranx m38 (2487429, ndmonlib f9548e2), same steps on a root copy (WSL ~/mh-keep-u7m38): run 1 the same skip return
and registers, writing 2 words 000000 000000 at 010036B; run 2 stops by name, "UEAdministrator (321B) function 7
after a program that ended neither by 0B, 65B nor a user break: not measured", at P=177226.
Open: the words real writes at X in each run. Boot 743 read X through the program page table (a plain address in the
debugger), so its 045065 172777 005063 are program code, not the answer. Boot 758 (row MHR-U7N7) reads them through
the data page table. Nothing is built until then.
Boot 758 (row MHR-U7N7, WSL ~/mlow-keep/b758-dbg.txt): the stop hit at both PLANC starts with the same registers
(PCR 004404, A=7 D=11 T=0 X=010036 B=010264), and the 8 words at dspace:010036 were 0 both times; no hit inside LED.
**Built 2026-12-28.** The cause was the start path, not 321B: mon_program_load took the ND-500 program's start
(LED, started by the ND-500 monitor, an ND-100 program of the same terminal that runs on and ends with its own 0B
after LED's) as the end of a program not measured, and set the user-break bits unknown, which a later 0B does not
clear. An ND-500 program started while an ND-100 program of the terminal runs now leaves the last error as it is
(mon_last_error_nd500_program_start). Test: test_321B_fn7_after_nd500_program_M42 (failed first). Two ND-100 starts
with no end between them still stop by name. To confirm on sintranx: the m39 LED-FORTRAN-A01 compare with boot 727.

**2026-12-25, another user from an ND-500 program built (MON lane high).** The lane-2 answers already in this entry are now given: -1 gives 127B FILE NUMBER OUT OF RANGE; a number that is no terminal but a device ndmonlib knows (2 and 3, as measured) gives 311B THE SPECIFIED DEVICE IS NOT A TERMINAL, by the same rule as the ND-100 worker. Nothing is read or written. A terminal number as the user, and any other number, still stop by name: not measured from the ND-500. Test: test_mon_handlers "ND-500 321B for user 2 and 3 (function 1)".

**2026-12-25, function 8 carved in the L07 bytes (MON lane high). This corrects the 2026-12-24 note.** That note
put the worker in 006-S3FS at 065453B. That was wrong: the code that matches the lane-2 traces is in 003-S3CP. The
JPL I at S3CP 065643B returns to 065644B, which is the L of the 341B that every traced 321B function 3 and 4 makes
(~/laneB-keep/querun2/emulator.err line 10491). S3CP 065747B is function 7's body, as carved in M192. In S3FS both
addresses hold other code. MCTAB[321B] = 065453B, MPPTA byte 4, TMCTA class 30B, as read before; the reading "page
table 4 = S3FS" was the wrong step. In S3CP:
- 065453B-065467B: B and L are saved in B-166 and B-167, and the function is the word at X+12 (the caller's A).
  Below 1 or above 10B gives the error in the constant at 065570B (not read).
- 065511B-065514B: function 10B (8) jumps straight to 066552B. Otherwise 065600B-065611B is a jump on the function
  (P + A from 065602B): 1 066455B, 2 066332B, 3 and 4 065641B, 5 066413B, 6 066521B, 7 065747B, 8 066552B.
- Function 8 at 066552B: it copies 45B words from B onward into the area at the constant 066656B, then loads
  B from 066657B (144200B) and X from 066656B.
  - The word at X+11 (the caller's D) not 0 and not 1 gives 025B (066571B-066577B).
  - B-103 (144075B) not 2 gives 174B (066600B-066605B). This is the measured ND-500 answer W1 174B.
  - When it is 2: B-103 is set to 0. The file in datafield (B-146) word 26 is closed and the word cleared. The file in
    word 23 of the entry the datafield's word 12 points to is closed and that word cleared (MON 43B twice,
    066606B-066620B). Then, while B-52 is not 0, it steps B-52 down by 2 and closes the two files of each pair at
    B-51 (066621B-066634B). Then MIN B-167 gives the skip return (066644B).
- Only two places set B-103 to 2, both in S3CP. Each opens a file with MON 50B and stores it in datafield word 26
  (word 27 = 1). It opens a second file and stores it in word 23 of the word-12 entry (word 24 = 1).
  - 102640B-102677B: sets B-103 to 2 only when it was 0.
  - 102747B-103001B: sets it unconditionally.
  - Function 8 closes exactly these two files. That the two are the command input and output of a MODE job, and that
    function 8 ends that job, is a GUESS, NOT VALIDATED. That the pairs at B-51 are nested jobs is NOT VALIDATED.
  - The symbol list names 102754B LOGDI and 102723B EXHEN, both inside this code. Which command it belongs to was not
    read.
- Function 8 stays a stop by name. Probe for boot 7, on lane 2 as SYSTEM: an ND-100 program that calls 321B function 8
  with D 0, typed at @ (expect 174B, P+1), and the same program as a line of a MODE file. Print A, T, the return and
  what the terminal does after it: whether the MODE file's next lines still run and where output goes. Also D 2 at @,
  to see whether 025B comes before 174B.

**2026-12-22, a user break and the end after it; functions 3 to 8 from an ND-500 program** (MON lane high). Measured
on lane 2 as SYSTEM on terminal 1 (nd-lang probes M2WT, M2E0, MOZS, M2CS, MOZP, command file lane2-commands/M2BK.cmds):
- an ESCAPE end, then a program that ended with 0B, then function 7: 0 5. The 0B end keeps the break (as ndmonlib
  already did; now measured);
- an ESCAPE end, then a program that starts the reader with 317B: 0 5; ERROR 00 AT 5, then the same chain:
  030060B 2 5. A chain keeps the last error as it was. Built: mon_last_error_program_chained no longer makes it
  unknown (test test_321B_fn7_break_and_chain, 2 checks failed before; the older check that expected a stop after
  a chain with a break now expects 0 5).
From an ND-500 program, a direct call with a descriptor (nd-lang probe M2G32), each the normal return with the code
in W1: function 7, count 48, nothing set: W1 0 and 48 bytes of 0 (twice); function 6, count 64: W1 0 and 48 bytes of
the UE table (023447B, then 0); functions 3 and 4, count 2, a word with bit 1 set: W1 312B, the area not written;
function 8: W1 174B. Built for those cases (test test_321B_nd500_functions_3_to_8, 5 checks failed before). Still
stopped by name from an ND-500 program: function 5, function 8 (the worker takes it when a word it saves is 2, not
read, the same stop as from the ND-100), functions 3 and 4 with bit 1 clear, functions 6 and 7 with another count,
and function 7 with a last error set.

**Later on 2026-12-22, function 7 with an error set and function 5 from an ND-500 program** (nd-lang probe M2G33,
command file lane2-commands/M2G33.cmds: PMOZP's ERROR 00 AT 5, then the ND-500 program). Function 7 gave 030060B 2 5
and zeros to byte 48; read again it gave 0 0 5: the read clears the code but keeps the address, so
mon_last_error_take no longer clears it (an ND-100 program sees two words when the code is 0, so it cannot see the
address). Function 5, count 64, with the words function 6 gave: W1 0, the area kept, function 6 the same after it.
Built for those cases (3 checks in test_321B_nd500_functions_3_to_8 failed before). Still stopped by name from an
ND-500 program: function 5 with other words, function 7 after a user break or with a code whose word 1 is 3.

**2026-12-22, function 7 long after a fault or a chain** (application lane, sintranx d078182: INSTALL-FH-C01 and
PLANC-100-A-I01 stopped at function 7 on terminal 36, logs-66 and logs-67). In both sessions the programs before
the stop all ended with MON 0B, except ERROR 24 (INSTALL-FH-C01, logs-67) and programs that started another one
(CC-100-A, NC-A06, CAT-CAT5-B06). ndmonlib's 0B end cleared only the error code, not its address (RERPR), and never
made an unknown state known again. So after the chain the state stayed unknown for the rest of the session.
Measured on lane 2 as SYSTEM (nd-lang probes MONVA, M2E0, MONVB typed one after another): after ERROR 24 AT 5 and a
program that only ended with 0B, function 7 read 0 0, and after 64B 46B it read 46B 3 0, not 46B 3 5. Built: the 0B
end writes 0 to both words and makes them known (test test_mon_handlers, 4 checks failed before). What 0B does with the user break: measured 2026-12-22, it keeps it (M2BK, above). After an end not
measured, function 7 still stops by name.

**2026-12-22, function 7 after a program that started another one** (INSTALL-FH-C01 stopped on sintranx after
INSTALL-DS-D's 317B started DS-XCOM-A06; nd-lang probes M2CE, M2CS and MOZS, lane2-commands/M2C.cmds, lane 2 as
SYSTEM). Measured:
- PM2CS's 317B "PMOZS" (the caller ends): PMOZS read 0 0, the same as typed at @. Built
  (mon_last_error_program_chained; test test_command_files). With an error or a break set before: measured
  2026-12-22 (M2BK, above), the chain keeps them.
- PM2CE's 317B "EMPTYP", an empty :PROG made by CREATE-FILE EMPTYP:PROG,0: SINTRAN III printed NO SUCH PAGE and 317B
  came back at P+1. The caller went on; it did not end. The next program after its MON 0 read 0 0.
- EMPTYP typed at @: NO SUCH PAGE, and the next program read 000022B 000003B 000000B (error 22B kept).
Built 2026-12-22 (MON lane low): 70B and 317B from an ND-100 program (one body, mon_work_317B_ExecuteCommand) of a
program file with no pages (mon_file_host_pages) print CR LF, NO SUCH PAGE, CR LF and come back at P+1; the host's
starter is not asked, so INSTALL-DS-D goes on past DS-XCOM-A06. The bytes are from a rerun of M2C.cmds (session log:
CR LF NO SUCH PAGE CR LF, then the probe's RN; at @ one CR LF more and error 22B kept). Test: test_command_files
(M2CE), which failed before. 70B on its own measured the same (probe M70E: CR LF NO SUCH PAGE CR LF, P+1, the next
program read 0 0; test M70E).
An ND-500 program's 317B, built 2026-12-22 (probe G31E as LANE2, nd-lang
docs/measurements/moncall-m42-empty-program-lane2-2026-12-22.md): 317B 'EMPTYP' of the own user's empty :PROG printed
CR LF, NO SUCH PAGE, CR LF, CR LF and the ND-500 program ended, unlike the ND-100 side. mon_command_execute_317 gives
MON_COMMAND_END_PROGRAM and the 317B handler ends the caller, nothing started (test G31E, failed before). Not
measured from an ND-500 program: a :PROG of the own user with pages, a shortened name, SYSTEM's empty :PROG (those
still get "" AMBIGUOUS FILE NAME, as Q31C/Q31D measured for SYSTEM's :PROG), the last error after it. Still open:
EMPTYP typed at @ under sintranx (the host's start), not compared here.

**2026-12-13, round 22:** function 7 with T another terminal a second time is built: lane 2 gave 0, 3, 0 again,
the skip, for T 7 twice and T 44B twice (nd-lang probe MPAD, `docs/measurements/round22-lane2-2026-12-13.md`
section 3; test `mon_handlers`). Still open: a terminal with a user logged in on it (needs a second log-in on
lane 2). Measured and built 2026-12-22 for function 7 (nd-lang probe M2PE, lane2-commands/M2PE.cmds, SET-AVAILABLE
first, SYSTEM logged in on telnet terminal 39 = 47B; test mon_handlers): idle, 0 3 0; after its PMOZP ended with
ERROR 00 AT 5, 030060B 2 5, then 0 3 0 (taken). Still open there: other functions, and a terminal whose last program
ended by a break or in a way not measured (they stop by name).

What SINTRAN III does, measured on lane 2 (SINTRAN III VSX/500 L on nd100x) with a direct
`call 37000000321B, 3, function, user, descriptor`, the form WP-500-N08 uses at 0x0809D6DC
(nd-lang probe G321J, `docs/measurements/user-environment-2026-12-02.md` section 5):

- the third argument is a descriptor [byte count:4][area address:4];
- function 1, count 48: 24 halfwords of the user's UEDAT record written, nothing after them,
  no error return; count 10: 10 bytes; user 0 and user 1 the same;
- a user logged in without User Environment: all 24 halfwords 0;
- SYSTEM after a User Environment log-in: halfword 16B is 6 (bit 1 set, the bit WP-500-N08
  tests), also 11B 10671B, 13B 407B, 24B 54127B.

What ndmonlib did: the ND-500 entry cleared K and wrote nothing, so WP-500 tested whatever its
stack held (halfword 20B was 0x0803 in an nd500x trace).

The fix: function 1 copies the session's UEDAT (the record the ND-100 path copies, all 0 unless
something wrote it with function 2) into the area, count bytes. A shell user has not logged in
through User Environment, so WP-500 now reads bit 1 = 0 for that reason.
Test: the G321J check in test_mon_handlers (failed before the change).

**Function 2 and the edges, measured later the same day** (nd-lang probes G321K, G321L, G321M,
`docs/measurements/user-environment-2026-12-02.md` section 6; plain log-in on ND5000.IMG as
SYSTEM and as LANE2, which has no SYSTEM rights, and SYSTEM after a User Environment log-in on a
copy of USER-ENV-C02.IMG - the same answers in all three):
- function 2 copies count bytes from the area into UEDAT, keeps the rest of UEDAT, does not write
  the area, no error return; function 1 then gives the bytes back (count 48: 24 halfwords;
  count 10: 5 halfwords);
- the count is unsigned and cut at 48 for both functions: 0 moves nothing, 50 and 37777777777B
  move 48 bytes; function 1 with count 9 writes exactly 9 bytes;
- user 1 is the same as user 0; user 2 and 3 give ERRCODE 311B THE SPECIFIED DEVICE IS NOT A
  TERMINAL and user -1 gives 127B FILE NUMBER OUT OF RANGE, nothing read or written (a logical
  device number, as the ND-100 worker sends T through LOGPH);
- the area itself in place of a descriptor gives 153B ILLEGAL ADDRESS REFERENCE IN MONITOR CALL.

What ndmonlib did: functions 2 to 8 returned success and did nothing; function 1 ignored the user;
a count of 0 or above 48 stopped by name.

The fix: functions 1 and 2 move count bytes (cut at 48) between the area and UEDAT, as measured.
Tests in test_mon_handlers (seven checks failed before the change).

Who calls functions 3 to 8: no ND-500 program found. Every ND-500 program with a 321B call
(NC-A06, LINKER-B01, PLANC-500-G00, WP-500-N08, FORTRAN-500-K02, LINKAGE-LOAD-H02, CAT-CAT5-B06,
FILE-COMPARE, AUTOMAKE-500-C00, CONVERT-DOM-A03, LED-NEW, LED-FORTRAN-A01) has it once, in one
library routine, and every call of that routine passes function 1 or 2, user 0, 48 bytes (nd500-dis).
On the ND-100 side User Environment's UE-MENU-C00:PROG calls functions 8, 7, 1 and 2 (SAA 10, 7,
1, 2 before 153321B); no program run in the shells uses it.

Still open, each stops by name:
- functions 3, 4, 5, 6, 7 and 8 from an ND-500 program: no caller found, not measured;
- functions 3 to 6 and 8 from an ND-100 program: 8 is called by UE-MENU-C00, not measured.
  Function 7 (the last error) is built as measured with nd-lang probes MONTA, MONTB and MONTC
  (2026-12-02; tests in test_mon_handlers, seven checks failed first): PLANC-100-A-I01 asks it
  when it starts. It stops by name after a program that ended neither by 0B, 65B nor a user
  break; the 7-word arm for FLQER = 1 is not read;
- a user other than 0 and 1 from an ND-500 program. From an ND-100 program T is a logical device (UEADM
  065562B-065576B, LOGPH); built 2026-12-13 as measured with nd-lang probes MOZY and R21A on lane 2
  (`docs/measurements/moncall-321b-other-terminal-lane2-2026-12-13.md`; tests in test_mon_handlers, nine checks
  failed first): another terminal with nobody on it, functions 1, 2 (its own 30B words, 0 at start), 6, 7 (0 3 0
  the first time) and 3 or 4 with bit 1 (312B); a defined device that is not a terminal gives 311B. Still stopped by
  name: a terminal with a user logged in on it, the caller's own terminal number other than 1, function 7 a second
  time on another terminal, functions 3 and 4 with bit 1 clear, 5 and 8 on another terminal, and a device that is
  on none of ndmonlib's device tables (lane 2 gave 311B for 400B and 174B for 177777B, but ndmonlib has no table
  of which numbers SINTRAN III has a datafield for);
- function 2 from an ND-500 program with an odd count: count 9 kept the low byte of halfword 4,
  count 1 put 0 into the low byte of halfword 0 (G321M); no rule fits both;
- a function outside 1 to 8 (see M33).

Not detected: a descriptor or area address that is not mapped (153B on SINTRAN III). The
context gives a handler no way to test an address; the same holds for every ND-500 call.

**Function 7 after ERROR 24, measured 2026-12-09** (nd-lang probes MONVA to MONVD on lane 2,
`docs/measurements/moncall-321b-fn7-2026-12-09.md`): a program ended by ERROR 24 (PRIVILEGED or ILLEGAL
INSTRUCTION, "ERROR 24 AT 5") leaves 031064B (the text 24), 2, 5 for the next program; read again 0 0. Built
as `mon_last_error_error24(at)`. Still open: the host (nd100x's run end, which prints the ERROR 24 line) does
not call it yet, so in sintranx function 7 still stops by name after such a program. In a programs sweep
of 2026-12-09 (37 stops at function 7) the program before was: stopped by name or not loaded 19 (8 of them
this same stop), left with ESCAPE or EXIT while it waited or computed 14 (an ESCAPE end is measured, 0 5,
but those paths do not record it), ERROR 24 1, a command or a normal end 3. After a program that ndmonlib
or the emulator stopped by name ([STOP]), which SINTRAN III never does, there is nothing to measure.

Built 2026-12-13 (nd-lang probes MOZP to MOZU, command files UE7, UE8A-UE8C on lane 2,
docs/measurements/round19-lane2-2026-12-13.md section 7): ND-100 function 7 after a program ended by MON 342B
ILLEGAL MONITOR CALL reads "00" (030060B), 2, the address printed; after 104B ERROR 12 "12" (030462B), 2, the
address; after 134B the last error is as it was (also M105). Still a stop by name: after a program ndmonlib stopped
by name (no SINTRAN III end to measure) and after other ends not measured (400B, faults). Not built: on lane 2 the
last error came back after a restart on the same pack, even after it was read and cleared; where it is kept was
not found.

Audit 2026-12-27, an answer with no measurement (left as it is until lane 2 answers; new-planc probe M3EA): when
317B ends the caller by starting another program (Q31I, Q31K, Q31O), and when an ND-500 program's 317B names an
empty program file (G31E, NO SUCH PAGE), ndmonlib closes the caller's files as at MON 0B
(mon_file_table_close_all_for_exit in mon_317B_ExecuteCommand.c). Nobody measured that. Boots 557 (M3EA) and 558
(M3EB) typed LIST-OPENED-FILES, which SINTRAN refused (TOO LONG PARAMETER), so the files were not listed; the rows
now type LIST-OPEN-FILES,, and M3EA is queued again. Boot 557 did show 317B 'BRF-LINKER-C01' starting the linker
(Brl:) and EXIT giving @. Correction: from an ND-100 program an empty program file does not end the caller. Boot
558 (M3EB) printed NO SUCH PAGE and 317B came back at P+1 with A as loaded (43B); the program went on, as M2CE
measured and ndmonlib already does. So that case has no file question.

Measured 2026-12-27, lane 2 boot 593 (row M3EA, MON lane high; base8, SYSTEM): the ND-100 probe opened M3EA:MAC with
50B (file 101B), then 317B 'BRF-LINKER-C01' started the linker. After the linker's EXIT, LIST-OPEN-FILES,, listed
only file 100B (the scratch file), as it did before the probe ran. So the caller's own file was closed, as ndmonlib
already does for an ND-100 caller. Not separated: whether it was closed when the linker started or when the linker
ended. Still not measured: the same from an ND-500 program, and the empty-program-file case (G31E).

Measured and built 2026-12-27, lane 2 boot 673 (row MHR-M3EF, MON lane high; base8, SYSTEM): new-planc probe M3EF
opened M3EF:MAC (101B) and started PM3EG through 317B. M3EG's 50B got 102B, and its 70B LIST-OPEN-FILES,, listed 100B
SCRATCH01:DATA, 101B M3EF:MAC and 102B M3EG:MAC. After M3EG ended, LIST-OPEN-FILES,, at @ listed only 100B. So the
caller's files are NOT closed when the program starts: they stay open while it runs, and its end closes them.
ndmonlib closed them at the start; now mon_command.c ends the ND-100 caller with mon_end_program_started_another
(no close), and the started program's mon_end_program closes them. The ND-500 caller's 317B (the execute_command
hook in mon_317B_ExecuteCommand.c) still closes them at the start: not measured from an ND-500 program.

## M41 - Typed-ahead bytes were tested for break and echo when they came in, with the wrong tables (fixed 2026-12-01)

A regression from M36 (ceceaef), found by nd500x test `mon_calls`. "HELP" CR LF typed before a
503B with break strategy 2 on device 0 read only `H`, and a 511B DVIO with echo strategy -1
echoed its reply.

What SINTRAN III does (NPL source):
- The input driver runs TECHO and TBREAK on a byte when it comes in only while DFLAG bit 5ECHO
  is on (MP-P2-TERM-DRIV 055025B..055036B). It turns 5ECHO off at the first break (055100B) and
  records in RSISTE the first byte it did not echo.
- TTGET turns 5ECHO on when a read finds the buffer empty (13-MRES-SINI 110616B). On a byte the
  driver did not test it does TECHO and TBREAK at read time, with the tables in force then
  (110652B..110671B).
- The ND-500 terminal read (DVINST 503B and DVIO 511B alike) first sets the call's break and
  echo tables from the message. It then reads the bytes waiting through TTGET, and gives 5ECHO
  to the driver only when none are waiting (MP-P2-N500 141160B..141402B).

So bytes typed after a finished line wait untested and are judged by the reader's tables.
ndmonlib ran the driver step on every typed byte when it came in, with the break-on-everything
rule of an ND-500 program before 4B.

The fixes:
1. The session has `tin_driver_echo` (5ECHO). mon_tin_arrive moves typed bytes through the
   driver step only while it is on. A break turns it off. A read that finds nothing in the
   buffer or the console turns it on. Other bytes stay in the console and get the same step
   when a read takes them.
2. 503B on device 0 sets its tables on the own terminal (device 1), whose tables the input
   buffer uses. Before, it set them on state 0, which nothing reads.
3. 511B sets its tables on the terminal as 503B does. This comes from the NPL; this path is not
   carved in bytes.

Starting state of 5ECHO is off. This is inference: the command line that started the program
ended at its break, which turned 5ECHO off.

Tests: `test_typed_ahead_line_read_with_503B_tables` and `test_dvio_511B_sets_terminal_tables`,
each watched failing first. nd500x e9933e1 built against this tree: ctest 65 of 65, mon_calls 90
of 90.

Not measured on lane 2: the echo time of a typed-ahead byte. It is now echoed when it is read,
not when it is typed, as the NPL says.

## M40 - A lost terminal line gave end of file (error 3); SINTRAN III gives 316B (fixed 2026-12-01)

nd-lang BUGS.md P14. A terminal has no end of file. SINTRAN III sets FLAGB bit 5LSTA ("line
dead") at a hang-up (MP-P2-TERM-DRIV 063503B and others), and every read then gives 316B
"terminal line is not connected": TTGET (13-MRES-SINI 110603B..110614B, NPL-SOURCE-2) tests the
bit first, before the empty-buffer test, so before No Wait, before the wait and before bytes
already typed; CHERR (RP-P2-MONCALLS 112314B..112316B) before any transfer; an ND-500 program's
terminal call ends with 316 (MP-P2-N500 141126B..141136B). ndmonlib gave error 3 (1B, 503B) or
stopped by name (310B, 50B X 0) when the host input ended.

Now: ConsoleIO `line_gone` (optional) reports the hang-up; a console without it is hung up when
its read gives the end of its input (a pipe or file at its end). The bit is the session's
`tin_line_dead`, set by `mon_tin_line_dead` in the shared input buffer and cleared when the
session gets a new console. 1B, 21B, 310B, 503B and 50B X 0 ask it first and give 316B. The
queued console hangs up with `mon_queue_console_hang_up`. Test `test_line_gone_gives_316B`
(watched failing first, 10 checks). Not run on lane 2 (the emulated line was not hung up).
Not done: the other calls on a dead line (2B output, 13B, 313B, 66B) - the NPL shows output
paths testing 5LSTA too (MP-P2-TERM-DRIV 062411B, 065412B); not built, not measured.

## M39 - A long host file type was cut in the abbreviation scan (fixed 2026-12-01)

sintran_resolve_abbrev (mon_file_table.c) copied a host file's type into 32 bytes and the
`dir/name` result into 256 with snprintf: a longer type was cut and could match a shorter wanted
type (gcc -Wformat-truncation warned). Now a host file whose name or type does not fit is skipped,
a wanted type that does not fit finds no file (-46, 056B), and the result buffer holds the
directory and a whole directory entry. Test `test_long_host_type_not_cut` (watched failing first).

## M37 - ADA-COMPILER-A00: three answers that differed from SINTRAN III (fixed 2026-12-01)

Compared with ADA's own monitor calls on lane 2 (SINTRAN III VSX/500 L on nd100x, nd100x's
monitor log), the same COMPILE ADA-DEMO 0 in the nd500x shell; nd-lang
\docs/measurements/moncall-237b-214b-2026-12-01.md\ section 3:

| Call | SINTRAN III | ndmonlib before | now |
|---|---|---|---|
| 41B after 50B opened ADA-DEMO:ADA, an abbreviation of ADA-DEMO-A00:ADA | object name ADA-DEMO-A00' | ADA-DEMO' (the name as typed) | the stored name (mon_file_table.c) |
| 214B, UserName passed as a descriptor (16, address) | the name at the address in the descriptor | written over the descriptor; ADA printed the user as () | at the address (mon_text_out_address, also used by 256B) |
| 162B to device 0, 16 and 23 bytes | normal, function value 0, nothing on the terminal | printed SOURCE FILE : ... on the terminal | nothing printed, normal return |

The library file TEST:ALIB ADA writes held ()TEST:ALIB; it now names the user. The NRF ADA
makes is byte-equal to lane 2. Tests: test_mon_handlers (50B abbreviated name, 214B with a
descriptor, 162B to device 0), each watched failing first. Open: what SINTRAN does with text sent
to device 0; that a text in place never starts with words that pass the descriptor test
(inference).

## M106 - LIST-RT-PROGRAMS, LIST-SERVERS, LIST-RT-ACCOUNT: layout built as SINTRAN III's, the values below are not kept and stop by name (open, 2026-12-09)

Built at the @ prompt (`mon_command_line.c`, test `command_line` `list_rt_commands`) from the carve of S3CP LRTPR
072744B, LSSRV 107053B and 122403B (NDInsight `tools/sintran-segment-carver/versions/L-VSX-500/re/command-processor/LIST-RT/`)
and lane 2 (nd-lang `docs/measurements/list-rt-commands-2026-12-09.md`, command file LRT1 as SYSTEM): the question
OUTPUT FILE:, an answer on the line, a second parameter passed over, NO SUCH FILE NAME framed for a file that is not
there, a new file in quotes, the abbreviations, the headings and the column widths. By the owner's decision of
2026-12-09 the contents are this system's own (its RT descriptions and its registered XMSG names), never the real
machine's. A value ndmonlib does not keep stops the command by name before anything is printed:

- LIST-RT-PROGRAMS of a terminal's background program BAKnn: PRITY (word 3), STATU (word 1), WLINK (word 13B), the
  register block (word 25B) and ACT1S/ACT2S (words 14B, 15B) are SINTRAN III's own state and not kept (M43;
  `MonRtDescription.kept`). Every system has BAK01 to BAK99 here, so LIST-RT-PROGRAMS always stops on BAK01 today.
  Lane 2 showed the idle BAKnn at priority 64 and BAK01 between 36 and 48 while it ran the command. Where they come
  from (Tuning Guide ND-30.049.1 chapter 10, checked against the lane-2 numbers): every background program is moved
  by the time slicer RTSLI, which runs twice a second and lowers a program's priority as it uses CPU time (240 ms a
  slice by default), by time slice class, with a random number of extra slices against phasing; a break character
  sets break priority 55B (45) when the priority is under the break limit 44B (36); an escape sets 60B (48). 45, 36
  and 48 are those three values. So PRITY of a BAKnn is the time slicer's state, not a fixed number.
  Carved 2026-12-09 (NDInsight `tools/sintran-segment-carver/versions/L-VSX-500/re/RTSLI/README.md`): RTSLI starts at
  STSLI 042107B in 025-S3IRPIT, the tables are in 044-S3IDPIT 006635B-007153B, one slicer unit is 12 clock ticks, the
  break limit in the L07 bytes is 40B (not the guide's 44B), and the "random" part is the low 4 bits of the program's
  own CPU-tick count. The idle 64 (100B) is the generated RT description's priority (BAK01 word 3 = 100B in the
  carve): a BAKnn never logged in is not in the slicer's list. Found 2026-12-09 (README sections 5-6): S3CP 106260B
  starts RTSLI with INTV on PARSL 146101B (RTSLI, 25, unit 1) and RT, so it runs every 500 ms (LIST-RT-PROGRAMS
  prints INTERV in whole seconds, hence 0); lane-2 samples of BAK01 walk class 0's chain 55B, 44B, 40B and a RETURN
  brings 40B (not 44B) back to 55B, confirming the break limit 40B (nd-lang
  docs/measurements/rtsli-time-slicer-2026-12-09.md). Stays stopped; what is still missing to build it here:
  (1) the per-program CPU-tick count - SINTRAN III adds 1 to CPUTI of the current program on each 20 ms level-13
  tick when the interrupted level is a user level (NPL MP-P2-2 ENT13, not read in L07 bytes); sintranx runs
  programs on nd100x/nd500x threads, and which measure of their CPU use stands for "ticks on a user level" is not
  decided or measured; (2) who sets the break bit on the ND-100 side (TSTBA/STBAC/XSTBA, MAC, bodies not found in a
  carved segment) and for which characters; the escape bit's ND-100 setter (S5ESC/XS5ES) likewise; (3) what log-out
  does to the record, the list and the priority (not in the NPL read, not measured: needs a second terminal on
  lane 2); (4) whether the 500 ms period runs on the clock or on CPU time when the machine is idle.
  **Built 2026-12-09 (mon_slicer.h, mon_slicer.c; tests `slicer` and `command_line` `list_rt_commands`, the latter 3
  checks failing on the code before).** RTSLI's tables and run as carved (re-read in 025-S3IRPIT 042107B-042332B and
  044-S3IDPIT 006635B-007153B); `mon_slicer_tick` is one 20 ms basic time unit (CPUTI + 1 for each program that runs
  ND-100 code, RTSLI every 25th, idle or not); RTENT's start at log-in (priority := 100B, CPUTI := 0); log-in sets
  status bits 2 and 3; log-out leaves the priority (PASSIVE); ESCAPE sets bit 3 (S5ESC, in mon_last_error_user_break).
  The break bit: TSTBA 005177B sets bit 4 only when the input datafield's word 4 (ISTAT) is not 0, i.e. a program waits
  for input (005200B LDA ,X 4 ; JAZ), and the driver tests for break only while DFLAG bit 0 is set (026-S3IMPIT
  055204B-055206B; TECHO 026031B and TBREAK 026106B called only then), set again by TTGET (025-S3IRPIT 045725B-045732B)
  when a read finds BHOLD 0. That is why the RETURN typed into a computing PSLBRK on lane 2 gave no break priority:
  nobody waited. Built in mon_terminal_input.c (`tin_reader_waits`) and `mon_slicer_line_typed` for the @ prompt's
  line. LIST-RT-PROGRAMS now lists BAK01-BAK99 from these records in address order with the RT-LOADER's programs:
  PRITY, the state (READY, IO-WAIT, PASSIVE), and P/ACT2S/ACT1S from the host (`mon_slicer_set_host`): the running
  ND-100 program's own P, else 0 - sintranx's @ prompt is host code with no P or segment (owner's rule of 2026-12-09,
  real layout, own contents). Not the same as SINTRAN III, by design: every program executing ND-100 code during a
  tick gets it (sintranx gives each terminal a CPU of its own; SINTRAN III gives the tick to CURPR only); a command at
  the @ prompt takes no tick (host code); the execution-queue reordering (FRWQU/TOWQU) has no queue to act on.
  Still stops: an RT-LOADER program that runs or waits.
- LIST-RT-PROGRAMS of an RT-LOADER program that runs, waits in the time queue or has REPEAT set: the state texts
  READY, W-QUEUE, RTWAIT, IO-WAIT and the time left need WLINK, TLINK and DTIM, which are not kept. A passive one
  is printed (PRITY = the ACTUAL line's priority, P = register 0, ACT2S then ACT1S, RTOFF).
- LIST-SERVERS: closed 2026-12-09. LSSRV walks S3CP's server table at 106660B, not XMSG's names: pairs { RT
  description, start code }, ended by 177777B, fixed at generation. The L07 carve holds NKSERV, NKNAME, PROMAN, EVMESG,
  BOPCOM, MTSERV with codes 2 0 2 0 2 2, the six lines lane 2 printed (NDInsight
  `.../re/command-processor/LIST-RT/README.md` section 4a). This system has no server RT programs, so its table is
  empty: the heading and the line end, with or without XMSG names (test `command_line` `list_rt_commands`). Which
  page table maps 106660B when LSSRV reads it with the PTM bit cleared is not found; the carved contents match lane 2.
- LIST-RT-ACCOUNT with entries in RTPROJ:DATA (not measured). The file was found on lane 2 (command file LRA1, nd-lang
  `docs/measurements/list-rt-commands-2026-12-09.md` section 3): with no RTPROJ:DATA, ACCOUNTING ERROR: FILE SYSTEM
  ERROR: / NO SUCH FILE NAME framed; with an empty one, an empty line; ACCOUNTS:DATA and PROJNAM:DATA change nothing.
  Those two cases are built (test `command_line` `list_rt_commands`).
  **Layout built 2026-12-12; real accounting is NOT built and stays open.** From nd-lang
  `docs/measurements/rt-accounting-2026-12-12.md` (ACC2 on lane 2) and the S3CP carve 122146B-122373B:
  START-RT-ACCOUNT and STOP-RT-ACCOUNT (one routine: RTPROJ:DATA opened, block 0's count, the name looked for block by
  block; ILLEGAL RT REFERENCE for a name that is not an RT LOADER program, RT PROG NOT IN FILE, the question
  `RT PROGRAM:`), and LIST-RT-ACCOUNT's rows: name 8, 3 spaces, project 16, the RT name right-aligned in 11, the time
  right-aligned in 7, ` SECS`. The time is a fixed 0 (`RT_ACCOUNT_FIXED_SECONDS`), by the owner's decision: this
  system keeps no RT accounting (no CPU time per program, no accounting clock, no dump to ACCRT).
  Built 2026-12-12 (ACC3, section 5 of that file): START and STOP with no RTPROJ:DATA (the accounting error framed
  with NO SUCH FILE NAME), with one of 0 pages (the same with NO SUCH PAGE), with a count of 0 (NO RT PROJECTS
  DEFINED); STOP's messages are START's; a second parameter is not read. Built 2026-12-12 from the S3CP carve: a name over 8 letters
  (START/STOP) has only its first 8 compared (122226B-122243B: at most 8 bytes taken with OREAD, the rest
  filled with spaces with OWRIT; the search compares 4 words); a file shorter than its count reads each block with
  117B (122253B), so a block inside the last page reads 0 and one at the end of the last page gives NO SUCH PAGE on
  the 0-page path (122363B). Test command_line list_rt_commands, 7 checks failed before. Still stop by name: a
  block that runs past the end of the last page (117B not measured there), names over 11 letters in the list, and
  which order rules when the file order and the description order differ (mon_rt's order is used). Neither case is
  measured on lane 2 yet; both rules are the carve's and 117B's.
- The three commands inside a MODE job with a parameter missing (not measured).

## M124 - XSGNI with no parameter gave the lowest system-name row, not the local one (fixed 2026-12-12); the XROUT handler carved, its row list not (open)

sintranx BUGS S82: COS-CONN-TO-E02 on a sintranx whose system number was above the other system's printed
`(REMOTE AND LOCAL SYSTEMS ARE THE SAME)` and `Returning to:` the other name. Its XSGNI with no parameter
(`00 45 00 00`) got the system-name row with the lowest number. Measured on lane 2 (nd-lang
`docs/measurements/xsgni-own-name-lane2-2026-12-12.md`): B = 200 LANEB with LANEA 100 defined, XROUT answered
`00 00 00 0E 01 04 00 C8 00 01 FE 05 "LANEB" 00`, the local row. `serve_gni` now answers the local row when the
local system has a name; with no local name the first system-name row, as measured before. Test `xmsg`
`test_xrout_gni_no_parameter_own_name` (gave LANEA before).

Carved 2026-12-12 from the L07 segment 077-S3XROU (NDInsight
`SINTRAN/XMSG/DOC/xrout-functions/105B-XSGNI/README.md`). XROUT's dispatch (002476B-002535B) takes the low byte
of word 0, turns a code 1-15 into code + 77B, checks it against 140B (96, XSMAX) and 100B (64) and jumps through
the 33-slot table at 002414B, slot = code - 64. The slots were checked by the two empty ones (70 and 72, the two
numbers XMSG-VALUES-L.SYMB leaves out) and by XSNUL (005107B: A := 0, the answer-with-status exit 002543B).
XSGNI is at 006123B: with no parameter the key asked for is 0 (status 33B instead when B-171 is zero); it walks a
row list and answers the row whose word 1 bit 0 is set and whose key (words 3-4) is the smallest at or above the
key asked for; parameter 1 of the answer is that key, parameter 2 the name. The code + 77B rule is now in
`serve_one` (test `xmsg` `test_xrout_low_code_is_code_plus_63`: code 6 stopped as `service 006B is not built`
before).

Still open: which rows that list holds and what word 1 bit 0 marks. Lane 2 answered the local row LANEB 200/1
with LANEA 100 defined, so the LANEA row is either not in the list or not marked; not read. Until it is, the
no-parameter rule in `serve_gni` stays the measured one.

Carved further 2026-12-13 (same NDInsight page, section 4): B-171 is the local system number, stored by
XSDLO (handler 011444, 011471); XSDLO takes a parameter 1 of 0 as that number (011456-011457), so
`DEFINE-LOCAL-SYSTEM 0` is answered 0 and not XRSYD. `serve_dlo` does so now (test `xmsg_net`, the
`dlo_zero` letter got 01 1A 00 00 before). Word 1 bit 1 marks a service (XSCRS sets it, word 2 = the
service points), which is the `03 02 <seats>` parameter 3 `serve_gni` already writes for a connection port.

Carved further 2026-12-13 (same NDInsight page, section 5): 020246 looks up the row with the name of
parameter 1 (status 6 without one) through 017663 (the name to 023566) and 021111 (walk by name, words
5 on); 021150 makes a row at the head of B-136 with words 1-4 zero; 021216 frees a row whose bit 0 is
clear unless 015226 says otherwise. Word 1 bit 2 is set on a row 017775 makes with entry A not 0 (XSDRN
always, XSCRS with parameter 3); a second row with the same name is allowed only when neither has it.
XSDRN without parameter 2 takes a name away: no parameter status 6, an unknown name status 2, both now
answered by `serve_drn` (test `xmsg_net` part 1, `drn_away` and `drn_none`, stopped by name before).
The name keys stay as given: a row's key (words 3-4) is written once, by 017775, so a name taken away
does not renumber the others; `serve_gni`'s count of earlier names gives the same keys only while no
name is taken away, and taking a defined name away still stops by name. Open: 015226, whether B-136 is
000102 (B not read), 017663's length word.

Round 12, 2026-12-13 (NDInsight XSGNI page section 5; nd-lang
`docs/measurements/xsdrn-take-away-lane2-2026-12-13.md`). 015226 read: it looks among the 76B-word records
between words 42 and 43 of the block at B-166 for one with bits 15 and 13 of word 1 set and words 25-26 =
the row's key; none: normal return, and 021216 unlinks and frees the row. B is 000240 (start-up 001626,
and every MON 200B XROUT made on lane 2 showed B=000240), so B-136 is 000102 and the lists are one.
Lane 2 also showed that XSDRN is privileged: 005707 calls 020156 before any parameter, which asks XFM2P
of the sender's port and answers XRPRV 10 unless it gives T 2. A program without XFPRV got `00 0A 00 00`
for a defined name (probe MONZL; its port's XFM2P T 1); after XFPRV (probe MONZM; T 2) XSDRN with no
parameter got 6, "NOSUCH" 2, "LANEB" 0, then XSGIN "LANEB" 2, XSDRN "LANEB" again 2, and XMSG-COMMAND
could give LANEB again. Built: `mon_xmsg_set_privileged` (XFPRV through the door, and the built-in
TADADM's start-up), XFM2P T 2 for a port of a privileged task, `serve_drn` answering XRPRV to a local
port that is not privileged and taking a defined name away (the row freed) when there is no link, no
route and no friend system - the only state measured; with any of them it stops by name, since what the
76B records are is not read. A remote name's key low half is now kept in the row
(`MonXroutRemote.seq`, the lowest free 1..127, 005741-005756), so a name taken away does not renumber
the others and a name given again takes the lowest free key. Tests: `xmsg_net` part 1 (XRPRV, the
take-away, D902 keeping 901/2 and D901 given again as 901/1; failed before), the XSDRN
senders in `xmsg`, `xmsg_net` and `tadadm` now give XFPRV first, as XMSG-COMMAND does. Still open: XSDRN
from another system (020177-020221, stops by name), the 76B records and routine 137302, and the words
that hold 020154 (007046, 007302, 007572, 010212, 012062, 015346, 016034) or 020156 (011427, besides
XSDRN's 006013): pool words of other handlers, their calls not read; no other service checks privilege here.

## M199 - 66B after a 1B that waited answers 0 with bytes still waiting (closed 2026-12-23: the probes' fault, no difference)

**Settled.** It was a fault in the probes, not in SINTRAN or ndmonlib. In nd-lang M35F, M35G and M35H the `MON 66` is
followed straight by `STA CNT`, with no `JMP *+1`. 66B gives the skip return on success, so the skip jumped over the
store and CNT kept its 0 (M66W, which has the `JMP *+1`, printed the counts). The ND-500 lane stepped SINTRAN's 66B
live on lane 2 with M35H and its keys (nd-lang docs/measurements/nd500-registers-2026-12-23.md section 24): ISIZE
044203B, the device-1 datafield 053607B, TYPRING 114040B (bit 15 set, bit 4 clear), LDT 50 and JPL I to 004475B, which
reads word 50B of the datafield's copy in bank 5 (physical 5:134063B) = 70B = 56, the bytes waiting; the call
skip-returns with A 56. ndmonlib counts the bytes waiting the same way, so nothing is built. The carve notes below,
the 121035B branch among them, are for a TYPRING with bit 4 set, which this terminal does not take. What follows is
the entry as it was written before this was found.


Measured on SINTRAN III VSX/500 L (lane 2, 2026-12-23), ND-100 programs, 4B break strategy 1 on
device 1:
- nd-lang probe M66W: ABC and then XY RETURN typed while the program ran a busy loop (no read
  waiting), then 66B: 6. After 1B gave A: 5. After 1B gave B and C: 3. After 1B gave X: 2. The
  bytes were echoed when 1B read them. So with bytes typed ahead 66B counts every byte waiting, as
  ndmonlib does (and as probe MC27 gave before).
- nd-lang probes M35G and M35H: a 1B that found nothing typed waited, the letters were echoed as
  they were typed, and the 1B woke at the 57th byte (M35). 66B right after it answered 0, and 0
  again after two more 1B calls each gave A, with some 50 bytes still waiting. Those bytes were
  there: after the program ended the command processor read them.
ndmonlib answers the count of bytes waiting in both cases, so in the second case it gives about 56
where SINTRAN gives 0. The cause is not found: in the terminal driver (MP-P2-TERM-DRIV) a byte
that comes in while a read waits is stored with the driver holding echo control (DFLAG 5ECHO), and
313B's worker (RP-P2-MONCALLS IBRSIZ) counts BHOLD, but which word 66B's terminal worker reads
was not carved (in the K05 carve, 003-S3COM 037175B ISIZE only fetches the device and goes on
through JPL I to a routine not yet read). So nothing is built and no test pins either answer.
Carve so far, 2026-12-23 (L07, NDInsight kernel-browser 025-S3IRPIT, nd100-dis on the words):
ISIZE 044203B calls GET0, then GZTRE (044276B, the device to a datafield in X; error to
044254B). With X 0 it gives the error. It loads TYPRING (X+3) and:
- if bit 15 is set and bit 4 is clear: LDT 50, JPL I to 004475B, then out at 044257B;
- if bit 4 is set: JPL I to XISWT 017622B (resident; it switches to the input datafield's bank)
  and then JMP I through 044270B, to 121035B. In this file that address holds TAD-looking code
  (AC1RE/IO2WR), so either the word is an address in another bank or this reading is wrong:
  NOT VALIDATED.
Which word gives the count is still not found. Next: read 004475B and the bank 044270B points
into, then a probe that prints 313B and 66B side by side after the wake.

## M201 - 114B from an ND-500 program on sintranx answered 0 CPU time (stop by name built; the count and the rate open)

The application lane, 2026-12-23: COBOL-85-K01 on sintranx (6dacbf0, ndmonlib 678a97b) printed "Lines/minute (CPU
time): n17727" after compiling a six-line program, where lane 2 prints 2000. Its two 114B calls (ND-500 MON log
~/app-ue/logs-bas72-cmp-cobol, calls 113 and 165) were answered W1 0. mon_cpu_time_units answered 0 because no ND-500
instruction had been reported for the session, without looking at the rate: an answer nothing measured.
Built: 114B for a program whose own machine has no instructions reported stops by name (mon_114B_GetTimeUsed.c;
test_calling "ND-500 114B with no ND-500 instructions reported", failed before).
Open, both the core lane's (nd500x and sintranx), from the ND-500 lane's reading of the code (nd-lang
docs/measurements/nd500-registers-2026-12-23.md section 22; NOT VALIDATED by a run):
- (fixed) nd500x nd500_mon_glue.c reported the ND-500 instructions (mon_cpu_executed) before mon_dispatch made the
  program's own session the one served, so on sintranx the count went to another session. nd500x 30bd09b serves the
  program's session for the count, kept per machine, with a test in test/test_run_stops.c; nd500x 1efc6be6, the pin
  in nd100x, has it (checked by MON lane low, 2026-12-27);
- sintranx gives no ND-500 rate (mon_cpu_rate_set); only nd500x's front end does, from an ini key, and the rate is
  not known. Ronny's answer to question 24 is to count emulated time; until a rate is measured on lane 2, 114B after
  the count is fixed stops by name for the missing rate.


## M227 - SYSTEM gets the public tier on another user's file (measured, no change, 2026-12-27)

MON lane low, 2026-12-26. mon_rights_for_user (src/support/mon_file_rights.c, line 147) gives every user that is
not the owner and not a friend the public tier, (word >> 10) & 0x1F, and SYSTEM is not treated apart. Lane 2 has
measured the public tier only for LANE2 on a SYSTEM file (nd-lang docs/measurements/file-access-2026-12-01.md);
SYSTEM on another user's file was never measured. Seen on sintranx m18: as SYSTEM, ND (DOMAIN-USER)PLANC-500-G00 gave
"DESCRIPTION FILE ERROR: (DOMAIN-USER)DESCRIPTION-FILE / NOT READ ACCESS", because the test root's file has no .xat
and DOMAIN-USER's default 1777B has public none (the real pack has 2077B, public R: a test-root data fault, new-planc
Q117). Lane 2 boot 163 (new-planc lane2-commands/MLB163.cmds, probe nd500-probes/G50V.PLNC) measures it: as SYSTEM,
read, write and append opens of a LANE2 file with public none and one with public R. When it reports, the measured
rule is built test first and this entry is closed.

Measured, 2026-12-27: lane 2 boot 539 (new-planc lane2-commands/MLB-SYSACC1.cmds, probe nd500-probes/G50V.PLNC), as
SYSTEM, not a friend of LANE2: LANE2's G50VA:DATA (word 1377B) and G50VB:DATA (word 37B), both public none, gave read
111B NOT READ ACCESS, write 106B, append 110B. SYSTEM gets the public tier like any other user, as mon_rights_for_user
already does; nothing changed in the code. A unit test in test/unit/test_file_rights.c holds the measured case. The
NOTIS lane's reading of why boot 425 still ran UE-LOAD:MODE (files put by ndtool --put get 2377B, public R) is in
new-planc docs/measurements/notis-lane-2026-12-23.md.

## M228 - 122B from an ND-100 program answers SERVER-ADM by two device values, not by the mechanism (open)

MON lane low, 2026-12-26. Commit e09aebf built 122B ReserveResource for SERVER-ADM's call (P=423B, A=327B, the list
holding the own terminal number, 0, 0): mon_122B_ReserveResource.c answers P+1 with A 177777B only when the part and
wait flag are 113004B and the device is 0 or 135004B, the two values seen (word 1 at the console on lane 2; word 44B
at terminal 36 under sintranx). That is keyed on the values, not on what SINTRAN does with the device the number names,
so any other terminal (the documentation lane on sintranx m18, an MCP terminal) stops by name: "this device, part or
wait flag was not measured". Lane 2 boot 172 (new-planc lane2-commands/MLB172.cmds) runs SERVER-ADM
at terminal 39 with a dump at the 122B. When it reports, the value check is replaced by the measured rule, test first,
with the two measured cases kept as tests.

Evidence, read by MON lane low in the ND-500/ND-100 MON log of the documentation lane's run (sintranx m18, a fresh test
root, SYSTEM, the first MCP terminal, SET-TERMINAL-TYPE ,93, then SERVER-ADM; log SERVER-ADM-20261226-013926-T37-1.LOG):
#4 143B answers A 0, D 45B, T 45B, X 0 (terminal 37); #5 122B with A 327B reads 327B: 45B, then 45B: 112520B (the
device), 330B: 0 and 331B: 0, then 0: 113004B twice (part and wait flag), and stops by name. So a terminal other than 1
or 36 gives a third device value (112520B here), and the value check stops it.

## M229 - 50B and the commands: "(USER)NAME" and a plain NAME never look in another entered directory (open)

MON lane low, 2026-12-26, from the application lane on sintranx m18 (NOT run by me): with floppy 210190K02-XX-01D
entered, typing IN-FORT-XX-K02 gave NO SUCH FILE NAME, (FLOPPY-USER)name went to the pack's own FLOPPY-USER (0 pages),
and LIST-FILES (FLOPPY-USER)IN-,, gave NO SPACE IN DEFAULT DIRECTORIES. Read in src/support/mon_path.c: only the
"(DIR:USER)" form looks in the entered-directory list (mon_directory_find, lines 301-320); "(USER)NAME" and NAME search
the default directory and then SYSTEM, a named user only in the default directory (lines 355-380). Not the same as
M207 (244B GetDirEntry answers every index but 0 as not entered), though both come from ndmonlib not using the
entered directories beyond the long form.
Not measured: what real SINTRAN does with "(USER)NAME" or NAME while another directory is entered. new-planc
docs/entered-directories-2026-12-18.md section 2 has only the long form (LIST-FILES (210518C03-SW-01D:FLOPPY-USER) listed
the floppy's 17 files). Lane 2 boots 171 (MLA-ADA, floppy 10745A00-XX-01D) and 177 (MLA-F5K, floppy 210190K02-XX-01D)
measure it: LIST-FILES in the three forms, and the program typed plain, as (FLOPPY-USER) and in the long form. The rule
is built test first from them.

## M230 - 50B of "(DIR:USER)NAME" for a missing file answers 73B from the pack's user with no pages (open)

MON lane low, 2026-12-26, from the application lane on sintranx m19 (log ~/app-keep/sys-c85-k01-m19, ND-500 monitor
call #53): with floppy 210177K01-XX-01D entered, 50B of "(210177K01-XX-01D:FLOPPY-USER)COBOL-85-K01", default type DOM,
answered 73B NO SPACE IN DEFAULT DIRECTORIES. The floppy has no COBOL-85-K01:DOM, so the file is really missing.
Read in src/support/mon_file_table.c: the no-pages rule near line 2750 says it is "only for a name with no directory
part" (GDEFD walks the default directories), but it tests !strchr(owner, ':') on parsed_user, and
mon_parse_sintran_name keeps only the user from "(DIR:USER)", so the test never stops it; the pack's FLOPPY-USER
(0 pages in USERS.JSON) then gives 73B. The same function has dir_named (set from fn.dir), and the rule near line
1036 tests !fn->dir[0]. Not measured: what real SINTRAN answers for this open. Lane 2 boot 182 (MLA-C5J) types
ND (210177J02-XX-01D:FLOPPY-USER)COBOL-500-J02 on real SINTRAN; the rule is built test first from it.

## M231 - Is the terminal's scratch file (file number 100 octal) open from log-in, or only once a program has used it? (done)

MON lane low, 2026-12-26, for the documentation lane. On lane 2, LIST-OPEN-FILES,, listed
"FILE NUMBER 000100 : (PACK-ONE:SCRATCH)SCRATCH01:DATA;1", but that was typed after UE-MEMAIN-C03 and ESCAPE (nd-lang
docs/measurements/215b-lane2-2026-12-17.md, probes MPEH and MPEI). sintranx m19 lists no file straight after log-in
(two empty lines and @). What real SINTRAN III lists straight after log-in, before any program has run, is not
measured. Lane 2 boot 197 (new-planc tools/image/lane2-commands/DOCLO1.cmds) types LIST-OPEN-FILES,, right after
log-in and again after UE-MEMAIN-C03 and ESCAPE; the rule is built test first from it.

Measured, boot 197 (WSL ~/mlow-keep/b197-session.log lines 94-96): the FIRST LIST-OPEN-FILES,, after log-in, with
only LIST-BATCH-PROCESS typed before it and no program run, lists "FILE NUMBER 000100 : (PACK-ONE:SCRATCH)SCRATCH01:DATA;1".
So on real SINTRAN III the terminal's scratch file is open from log-in. Open: building it in ndmonlib (log-in opens it
as file 100B), test first; and whether it is the log-in or the first command that opens it is not separated by this boot.

Built, 2026-12-26: mon_login_done opens the terminal's scratch file for the session that logged in, through
mon_ensure_scratch_file (so only when auto scratch is configured, and not after a program of the log-in closed it).
Before, 100B was opened only before a program, so LIST-OPEN-FILES,, straight after log-in listed nothing. Test:
test/unit/test_sessions.c login_opens_scratch (failed before the change). Still open: whether the log-in or the
first command opens it on real SINTRAN; the log-in is taken.

## M232 - LOAD-REENTRANT-SEGMENT of a :BPUN file: the RT LOADER's header-block check is not built (open)

MON lane low, 2026-12-26. On lane 2 (new-planc boot 189, tools/image/lane2-commands/MLB189.cmds, base8, SYSTEM at @),
LOAD-REENTRANT-SEGMENT (SYSTEM)LRA:BPUN LRSA, with LRA the DRA probe of make-dump-reentrant-bpun.py, printed
CR LF "ERROR IN HEADER BLOCK OF PROG-FILE" CR LF CR LF "ERROR DETECTED BY RT-LOADER IN BUILDING SEGMENT" CR LF and @,
no segment made. Which header words the RT LOADER checks, and what makes a block header wrong, is not read (the loader
is not carved for it), so ndmonlib cannot tell a bad header from a good one by the mechanism. Until then a :PROG
header that build_pages cannot use still stops by name. A :BPUN is made reentrant with DUMP-REENTRANT (built).

## M233 - LOAD-REENTRANT-SEGMENT: a third parameter, and the answer to its SEGMENT NAME question (open)

MON lane low, 2026-12-26. On lane 2 (boot 189, as M232): LOAD-REENTRANT-SEGMENT (SYSTEM)LRP LRSF X printed nothing and
gave @; whether the X is ignored or used is not shown, and LIST-REENTRANT does not list plain segments, so it is not
known whether LRSF was made. The manual (ND-60.128.5, LOAD-REENTRANT-SEGMENT) gives two parameters only; the S3CP body
LRESE (L07 carve 043171B) is not read for a third. LOAD-REENTRANT-SEGMENT (SYSTEM)LRP with no segment name asks
"SEGMENT NAME: "; the row typed a wrong answer there, so the answer is not measured. Both still stop by name. Lane 2
boot 209 (MLB209.cmds) answers the question with LRSI, types the bare command, and lists the segments with
LIST-SEGMENT.

## M234 - LIST-SEGMENT, LIST-SPOOLING-QUEUE, LIST-SPOOLING-FORM, LIST-REMOTE-QUEUE, LIST-TITLE, LIST-EXECUTION-QUEUE: only the empty answer built (open, 2026-12-26)

**2026-12-28, LIST-SEGMENT of a name no segment has, built (MON lane high; the owner's answer to Q127: ndmonlib may keep
its own segment list).** Lane 2, boot 772 (row MLA-PICD1, as SYSTEM, ~/mlow-keep/b772-session.log line 178):
LIST-SEGMENT PICD01 printed CR LF "ILLEGAL SEGMENT NAME" CR LF CR LF, then @. ndmonlib gives that for a name on the
line that is in neither SINTRAN's own segment names nor the host's segment list (mon_segment_number_sixbit, as UNFIX
uses). Test: test_command_line list_commands_lst1 (failed first). Still stopped by name: a number, a name a segment
has (its print: Q156, boot 766), and a name typed as the answer to the question.

MON lane high. Lane 2, boot 192 (row LST1, user SYSTEM on terminal 1, ~/mlow-keep/b192-session.log offsets 2104 to
3004; new-planc docs/measurements/list-commands-2026-12-26.md). These had no row in mon_command_line.c. Built at the
@ prompt (tests list_commands_lst1 in test_command_line; 10 checks failed first):
- LIST-SEGMENT asks "SEGMENT (NAME OR NUMBER (OCT)): "; an empty answer gives "ILLEGAL SEGMENT NUMBER" CR LF, with
  no line before it after the echo.
- LIST-SPOOLING-QUEUE and LIST-SPOOLING-FORM ask "PERIPHERAL FILE NAME: "; empty gives CR LF "AMBIGUOUS FILE NAME"
  CR LF.
- LIST-REMOTE-QUEUE asks "REMOTE COMPUTER: "; empty gives CR LF "AMBIGUOUS FILE NAME" CR LF CR LF.
Still stopped by name:
- LIST-SEGMENT of a segment: LIST-SEGMENT 1 printed SINTRAN's own segment table (FIRST PAGE 0B, LENGTH 376B, SEGMENT
  FILE 0B, MASS. ADR 0B, WPM RPM FPM RING1), which ndmonlib does not keep.
- A peripheral file or a remote computer named (not measured).
- LIST-TITLE: lane 2 printed the start-up title block, then @ with no empty line. Which values a system without
  SINTRAN's generation should show there is not decided.
- LIST-EXECUTION-QUEUE: lane 2 printed one RT program name a line (RTRFA, XROUT, 5SWAP, BAK01, ERS3WD, BCH01, DUMMY),
  then an empty line. ndmonlib keeps no execution queue (as for READY in LIST-RT-PROGRAMS, M106).
- Through 70B or 317B: not measured, no door.
LIST-DEVICE, LIST-DEVICE-FUNCTIONS and LIST-ALL-OPEN-FILES wait for row LST2 (boot 192's row gave them too few
answers).

## M235 - LIST-TERMINATION-HANDLING at the @ prompt: what is built and what still stops (open, 2026-12-26)

MON lane high. Built 2026-12-26 from MON lane low's boot 170 (row MLB170, SYSTEM, base8, nothing defined;
~/mlow-keep/b170-session.log; test command_line, 3 checks failed first):
- `,B,,` (the UE installer's form) and `B,TERMINAL` print CR LF CR LF NO TERMINATION DEFINED! CR LF CR LF after the
  echo and ask nothing; empty parameters after the second are passed over.
- No parameter asks "RT OR BACKGROUND? ".
Still stopped by name, not measured:
- the answer to "RT OR BACKGROUND? " (the row typed none);
- a third parameter that is not empty;
- B,TERMINAL with a termination defined, RT,TERMINAL, RT to a file, a file with a termination defined;
- another user than SYSTEM, a kind other than RT or BACKGROUND.
Boot 120 (MLB120) also typed LIST-TERMINATION-HANDLING after DEFINE-TERMINATION-HANDLING, but its COPY-FILE lines
had source and destination the wrong way round, so the files it wrote were never shown; not used here.


## M236 - UE-INST-C07: <floppyrev> is defined in sintranx and undefined on real SINTRAN (open)

MON lane low, 2026-12-26, for the NOTIS lane and the install-docs lane. Cause NOT VALIDATED.

- Lane 2 (new-planc boot 178, row MLB161, base8, the User Environment C07 floppy, WSL ~/mlow-keep/b178-session.log
  lines 126-132): the installer printed "Undefined variable referenced" at
  @COPY-FILE "UE-ERMSG-<floppy_lng>-<version><floppyrev>:ERR" (<cpu>:FLOPPY-USER)UE-ERMSG-<floppy_lng>-<version>:ERR
  and again at @SET-FILE-ACCESS UE-ERMSG-<floppy_lng>-<version><floppyrev>:ERR",R,R,RWACD; the file it then made is
  (PACK-ONE:SYSTEM)UE-ERMSG-SW-C:ERR.
- sintranx (run sue7, WSL ~/notis-lane/sx/sue7/run.log): no "Undefined variable" line; MON 256B named
  (210079N08-SW-02D:FLOPPY-USER)UE-ERMSG-SW-C06:ERR;1 (run.log line 1926), so <floppyrev> had a value.
- The MON 66B calls that return to 103357B are NOT the difference: on both machines they go in with A 1 and come back
  skip with A 0. Only D going in differs, and it differs between sintranx runs too: the value after 7 is 53B in
  monlog ...-T1-2.LOG (line 4647), 43B in ...-T1-3.LOG (line 4763) and 0 in ...-T1-4.LOG; lane 2 (b178-emulator.err
  line 10931 on) has 7, 16B, 7, 16B, 7, 17B. That D looks like a register the program left over (NOT VALIDATED).
  Where the defined or undefined <floppyrev> comes from is open.
- One MON call is made in sintranx and not on real SINTRAN. sintranx makes a MON 256B (FullFileName) that returns
  to 074373B with X at the name "(210079:FLOPPY-USER)UE-ERMSG-SW-C" (sue7 monlog ...-015714-T1-3.LOG call #122,
  line 5081; in A 1411B D 60B T 1272B X 1275B). It answers "(210079N08-SW-02D:FLOPPY-USER)UE-ERMSG-SW-C06:ERR;1"
  (run.log line 1926), which is where C06 comes from. Real SINTRAN (b178-emulator.err) makes 256B returning to
  074373B five times, all with A 720B T 601B X 604B, and never this sixth one. Read by the NOTIS lane, and not
  checked here: the two runs are the same up to the 117B at 103567B and a 62B; after that, lane 2 makes 37 66B
  calls, two 43B and the error text, while sintranx makes 28 66B calls, then this 256B, then 14 more 66B calls.
- Ruled out: the first SAVE-file read. The lane-2 dump at the 3rd 117B (b178-dump.bin, D 020254B-022024B, 873
  words) equals what sintranx's 117B call #48 wrote there (NOTIS lane, scratch notis-cmp.py).
- Open: the next 117B (sintranx #49, 32767 words into 100001B-177777B) or later. Lane 2 boot 222 dumps memory at the
  first of those 66B calls, which shows memory after that read.

## M237 - 60B 132B LIST-STANDARD-DOMAINS: built from lane 2; the cases not measured stop (open, 2026-12-26)

ND-500 lane, 2026-12-26. ND-500-MONITOR LIST-STANDARD-DOMAINS stopped in sintranx at "N500M (60B) function 132B from
an ND-100 program: not measured".

- The source (5P-P2-MON60.NPL): 132B is LISYDOM (line 255), with no parameters (PARANT 10B, line 316), 5NOPAR in the
  table of what is copied in (5IFUNC, line 1331) and RET5 in the table of what is copied back (FUNCS, line 1939).
  SINTRAN hands the job to the ND-500 system monitor, which prints the list on the terminal.
- Lane 2, MON lane low boot 253 (WSL ~/mlow-keep/b253-dbg.txt): the call at 146256B with list A 000365 took the skip
  return with A 0, D T X as loaded; neither the area from 042053B nor the first 16 words at 401B changed. The bytes,
  boot 200 (WSL ~/mlow-keep/b200-session.log): after the program's own CR LF (its MON 2B, in boot 253's MON trace),
  for each domain two CR LF, the name in 20 places and "(Standard domain is initialized)" CR LF, the program
  segment line CR LF and the data segment line with no line end. After the call returns the program prints CR LF
  and "ND-5000: " itself (boot 253: MON 2B 15B and 12B at 176274B after the GRET of this 60B).
- Fixed 2026-12-26: the first build (5694e02) printed one CR LF before the first domain and ended every line with
  CR LF, so sintranx m23 printed one CR LF too many before the prompt (byte 763 of boot 200's 772, all bytes before
  it the same). The test was built on that misreading; it now holds boot 200's bytes exactly.
- Built (src/handlers/mon_60B_N500M.c, list_standard_domains; test test_nd100_60B_list_standard_domains): the list
  from SINTRANX/STANDARD-DOMAINS.json, the segment as P's top five bits in decimal, the file as (PACK-ONE:USER)NAME
  with :DOM, or :PSEG and :DSEG, and ;1.
- Open, each stops by name before anything is printed: no standard domain at all; a name of 20 characters or more;
  a file whose user is not a whole user of USERS.JSON (a short name given to DEFINE-STANDARD-DOMAIN), or with
  another directory than PACK-ONE; P and THA on different segments. "(Standard domain is initialized)" is the only
  state measured (a fresh boot that started none, and a domain just defined); what makes another text is not known.

## M238 - LOOK-AT: stops by name; its dialogue after READY: waits on question Q125 (open, 2026-12-26)

- **What happens.** On sintranx m22, BACKUP-SYSTEM I05's load mode job reached `@LOOK-AT SEGMENT DMASEG`. ndmonlib had
  no row for LOOK-AT, so sintranx printed "LOOK-AT: not in sintranx yet". Now ndmonlib has a row that stops every
  form by name: "LOOK-AT is not built yet: the lines it reads after READY: have nowhere to go (question Q125)".
- **What real SINTRAN does.** Lane 2, MON lane low's boot 244 (BACKUP-SYSTEM I05; the job's output file
  (SYSTEM)BACKUP-LOAD-I:OUT): `@LOOK-AT SEGMENT DMASEG`, `READY:`, `10/ 000000 1`, ` 000503 .`, `-END`.
- **The code.** L07 S3CP, LOOKA 112134B to 113045B; the full carve is in new-planc
  docs/measurements/look-at-carve-2026-12-26.md. After READY: LOOK-AT reads lines of its own: `<octal>/` prints the
  word, a number and RETURN stores it and moves on, RETURN alone moves on, `.` saves the segment (MON 164) and
  prints -END.
- **Why it is not built.** Those lines (typed, or from a MODE job) must reach LOOK-AT. ndmonlib has such a route only
  for the RT LOADER (MON_COMMAND_RT_LOADER). A second one needs a new result kind and sintranx code to route the
  lines. That is a new interface between ndmonlib and sintranx, which is Ronny's decision: question Q125. The
  words themselves are there already (DMASEG is an RT-loader segment, MonRtSegment.image).
- **When Q125 is answered:** build SEGMENT <name or number> with `<octal>/`, a number then RETURN, RETURN alone, and
  `.`, test-first from boot 244. Every other form keeps stopping by name.
- Test: test/unit/test_command_line.c, "LOOK-AT SEGMENT DMASEG" stops by name and names Q125.

## M239 - A program name of a user with no pages reserved, at @ and through 70B/317B (open, 2026-12-26)

Built 2026-12-26 from real boot 177 (lane 2, base8, SYSTEM; WSL `~/mlow-keep/b177-session.log`):
`(FLOPPY-USER)IN-FORT-XX-K02` typed at @, PACK-ONE's FLOPPY-USER at 0 pages and with no files, printed
`"(FLOPPY-USER)IN-FORT-XX-K02"` CR LF `NO SPACE IN DEFAULT DIRECTORIES` CR LF CR LF. That is the rule LIST-FILES
and the opens already follow (M170). Before this, ndmonlib gave NO SUCH FILE NAME (found by lane 7).
`mon_file_find_program` now gives 073B when a program name with a user and no directory part is not found, the user
has no pages, and the user has no files.
Open: the same user holding files (the name not among them) was not measured. It stops by name rather than give
either answer; MLB-FLU0 is queued to measure it. Not measured either: a 0-page user's program name with no user part
(the own user), and a 0-page user whose program is there.

## M241 - two file numbers for an ND-500 open: what was not measured (open, 2026-12-27)

`docs/FILE-NUMBER-SPACES.md` describes how ndmonlib keeps them. The cause was the COBOL-85 K01 linker on m24. It
asked for 117B on a reopen, then gave `SET-PERMANENT-OPEN 101B` through 70B. 70B stopped by name, because the asked
number had been used as the slot. Every point below is still open:
- the ND-100 number of a 100B-177B open made by an ND-500 program. The carve says it is the lowest free slot. Lane 2
  has not confirmed it (boot 320 will show it);
- a number the ND-500 table holds already: ndmonlib gives 105B (-54), as for 2-77B, but the carve has 130B;
- an ND-500 open with 0 when the ND-500 table holds m and has no number free in 130B-177B. ndmonlib stops by name
  (MON_OPEN_ND500_NUMBERS_FULL), because the path at S3SM5 103071-103103 has not been measured;
- whether an ND-500 program can reach, by its ND-100 number, a file that no ND-500 50B opened (for example one a
  command opened). ndmonlib lets it;
- which number 257B (OpenFileInfo) gives back to an ND-500 program. ndmonlib gives the slot;
- the ND-500 entries that still read no file number (they stop by name, so they are not affected): 7B, 10B, 14B,
  42B, 67B, 77B, 125B, 236B, 252B, 272B and 306B. The terminal calls 17B, 52B, 310B and 313B go through
  mon_file_terminal_device and do not convert.

## M240 - LIST-RT-DESCRIPTION of a background program (BAKnn) stops by name (open, 2026-12-26)

LIST-RT-PROGRAMS lists the background programs BAK01-BAKnn from MonSystem, but LIST-RT-DESCRIPTION looked only at
the RT-LOADER's programs. So it answered ILLEGAL PARAMETER for BAK01, as for a name no program has (the documentation
lane's m23 sweep). Real SINTRAN (lane 2 boot 191, `~/mlow-keep/b191-session.log`, BAK01 and BCH01) prints a
different screen for them: BACKGROUND PROGRAM, the wait state, TIMESLICED and CLASS, LAST STARTED, the CPU time in
seconds, the registers and the reserved datafields. Most of these are not kept here. It now stops by name. To build
it: decide where each field comes from (the session's own program and its registers, the time slicer's class and
priority, the open files as datafields), then compare line by line with boot 191.

## M246 - COPY-FILE onto an indexed file kept no page count; FILE-STATISTICS on the copy stopped by name (fixed 2026-12-27; a source with a hole not measured)

**Seen.** sintranx m30, NOTIS lane run sds31: the NOTIS-DS D04 installer's COPY-FILE (SYSTEM)DS-SERVICE-D04:PROG <-
(NOTIS)DS-SERVICE-D04:PROG wrote a side file with no ndfs.pages_in_file, so FILE-STATISTICS on the copy stopped with
"the pages of an indexed file are not kept". The source's side file held 84 pages, 172032 bytes, no hole.

**SINTRAN III** (lane 2, NOTIS lane boot 389, WSL ~/mlow-keep/b389-transcript.txt lines 234-243): the same copy showed
"84 PAGES , 172032 BYTES IN FILE", as its source.

**Fixed.** `mon_file_copy` takes the source's pages as FILE-STATISTICS gives them (`file_pages`, the code FILE-STATISTICS
uses) before the bytes move. When they are known and are the source's bytes rounded up (a file with no hole),
`copy_pages` keeps that count in the copy's side file, never fewer than the copy had (an indexed file keeps its
pages, as at a close: `store_written_pages`). Test: test_file_info.c, test_copy (failed before the fix).

**Not measured, so the copy's pages stay not known:** a source with more pages than its bytes fill (a hole, or bytes
set to 0 by an open with W), and a source whose pages are not known. Whether SINTRAN III counts the pages it writes or
takes the source's count is NOT VALIDATED: for a source with no hole both give the same.

## M245 - ND-500 CPU time (114B, TIME-USED, the batch end) is instructions over a rate; SINTRAN III counts ND-100 clock ticks (open, 2026-12-27; owner question Q137)

**What ndmonlib does.** `mon_work_114B_GetTimeUsed` (and the ND-500 line of TIME-USED and the batch end's CPU time,
through `mon_cpu_time_units`) gives the instructions the run library reported (`mon_cpu_executed`) over the machine's
instructions a second (`mon_cpu_rate_set`). sintranx sets no ND-500 rate, so an ND-500 program's 114B stops by name
("the host gives no instructions-a-second of this machine's CPU": round 72, row NC-A06).

**What SINTRAN III VSX/500 L does** (carved, L07, NDInsight `tools/sintran-segment-carver/versions/L-VSX-500/re/
segments-ref/026-S3IMPIT/026-S3IMPIT.asm`, read 2026-12-27): on every basic time unit (20 ms) the level-2 clock routine
ICLK (033073B) calls 500HIST (133024B), which, when the ND-500 is running, takes the ND-500's current process and adds 1
to the two-word 500TU at offset -10 of its message buffer in the 5MPM bank (133251B AAX -10, LDDTX, RADD AD1, RADD ADC,
133255B STDTX; NPL MP-P2-N500.NPL line 280 "Increment nd-500 cpu time used"). An ND-500 MON 114 is answered on level
12 from the same two words (137252B SAT 114, ... 137260B AAX -10, 137261B LDDTX), not by the ND-100 TUSED worker. The
lane-2 figure fits: 3750 ticks of 20 ms is 75 s, and TIME-USED then showed 1 MINS 15 SECS (probe GTPC, 114B YAML).

**So** the time is a count of 20 ms ND-100 clock ticks while the process is the ND-500's current process, not
instructions over a rate. Changing it needs the host to count those ticks: a host API change, put to the owner as Q137
(the coordinator recommends ticks of the emulated ND-100 clock). Until it is answered nothing is built, and 114B from an
ND-500 program on sintranx stays a named stop.

**Measured 2026-12-28** (lane 2, boot 786, row MLB-GTPW2, probe GTPW, MON lane low): an ND-500 program's 114B did not move
over a 5 s 104B hold and moved only while the program ran, in steps of 1 (20 steps in a 114B loop, about one per two
113B basic units: fits ticks spent inside the 114B call not counting, NOT VALIDATED). nd500x never writes 500TU
(ndbus_servicer.c), so on lane 2 the count is SINTRAN's own clock code. The ND-500 reader is MP-P2-N500.NPL 137052
(IF A=2TUSED ... AAX 500TU; LDDTX); the adder 500H2 133021 counts only when GETC5PROC gives a process.

**Not measured** (lane-2 row MLB-TU500, probe GTPD, boot 467): who clears 500TU; the test in 500HA (133174B) for a
tick to count; whether TIME-USED's ND-500 line prints the same count (read at 025-S3IRPIT 072516B into BD5TUSED, not
followed to the printout).

## M244 - 44B GetUserEntry with a shortened name that fits one user stopped by name; SINTRAN III gives that user (fixed 2026-12-27)

What happened: NOTIS-DS D04's DS-XCOM-A06 on sintranx m29 (WSL ~/notis-lane/sx/sds21/monlog/DS-XCOM-A06-20261227-
062521-T1-2.LOG, call #5804) made 44B with "ND-OPERATION'", the start of the one user ND-OPERATIONS, and ndmonlib
stopped: "a shortened user name that fits one user". On lane 2 (NOTIS lane boot 389, WSL ~/mlow-keep/b389-emulator.err
line 15977) the same call, same registers, came back with the skip, A 000330B as loaded.

Built: 44B now uses mon_user_match_shortened, the rule 213B already uses (COMPS: a start of the name, '-' to the next
'-'; nd-lang probe MONFH). Test: test_sessions "44B USER-ENV, the start of one user only" (failed before). Not read on
lane 2: the entry written (the trace has no memory), so that it is the whole user's is NOT VALIDATED for 44B.

## M243 - 50B with the name read from the terminal stopped by name on ESCAPE; SINTRAN III gives the user break at RETURN (fixed 2026-12-27)

What happened: TNCT-2039B (BPUN-FILES) asks "SPECIFY FILE-NAME FOR NCT:" and reads the name with 50B, X = 0. On
sintranx m28, ESCAPE, ESCAPE, RETURN stopped by name: "OpenFile (50B): the input ended while the file name was read
from the terminal" (WSL ~/mlow-keep/sx-tnct-m28.txt). On lane 2 (MON lane low boot 380, new-planc row MLB-TNCT2, WSL
~/mlow-keep/b380-transcript.txt) each ESCAPE printed nothing for 30 s, and RETURN gave "USER BREAK AT    2176B" and
@; the 50B at P=000132B had no return in the MON trace.

Built: mon_escape_ends_program (src/support/mon_file_table.c), one rule now used by 50B and 503B: with a 300B user
escape handler on it stops by name (not measured for these calls), else the break is noted and the program ends
(mon_end_program_user_break). 50B takes it when RETURN has ended the line, as measured. Test: test_mon_handlers,
"two ESCAPEs then RETURN" (failed before). The carve read (STRNG 041413B, SINBT 031000B, FGET 102517B) tests no escape
bit; why the break waits for RETURN is not read (the terminal byte comes through LOGPH and the driver, not carved).

One ESCAPE then RETURN (row MLB-TNCT1E, MON lane low boot 446) also gave "USER BREAK AT    2176B": test
"one ESCAPE then RETURN".

Open: ESCAPE with a 300B handler on; the ND-500 form.

## M242 - 511B DVIO wrote its prompt twice when nothing was typed yet (fixed, 2026-12-27)

Measured on lane 2, boot 316 (session.log bytes 1900-2700, LINKER-B01 at terminal type 93): at
"NDL(ADV): " the field clear (ESC[6;11H ESC[0m, 69 spaces, ESC[0m ESC[6;11H ESC[0m) comes out once,
then the echo of the line typed after it; the same at line 7. sintranx on m26 wrote it twice: when
the read found no input, the call waited without being committed and, made again, wrote the
prompt again (only a wait with part of a line typed was marked). 503B now marks the call in both
waits, and 511B skips its prompt for the call marked. Test: test_reads_wait_outside, both with and
without a host that waits outside the call. Not measured: whether the second prompt caused the
later difference after a typed ESC (sintranx waited in 503B, real ended the linker); that case is
to be run again.

## M267 - ENTER-DIRECTORY: the stop text for a host answer of -1 names the wrong reason (open, 2026-12-28)

run_enter_directory and enter_directory_from_program (src/support/mon_command_line.c) print "the host has no
discs to enter (no enter_dir)" for every -1 from mon_hf_enter_dir. But the host interface (mon_host_files.h,
enter_dir) defines -1 as "the host cannot tell", and sintranx's d_enter_dir answers -1 for several cases: a disc
name it has no drive for, another unit of the main pack's drive, an empty floppy unit, and a first ENTER of the
main pack under another name. So the text is wrong for all of them. The command still stops by name (it does not
give a false answer), but the reason is wrong. The host cannot say which case it is through -1, and a new code
for the interface is not something this lane may add on its own, so the text stays and the case stays open here.
What real SINTRAN does for an empty floppy unit, measured once (WSL ~/n500-lane/r1/session.log line 110, nd100x,
floppy unit 0 loaded, unit 1 empty): `ENTER-DIRECTORY ,FLOPPY-DISC-1,1` printed CR LF, then
"DEVICE ERROR (DEVICE-FUNCTION READ-LAST-STATUS TO GET STATUS)" and @. To be measured again on base8 as SYSTEM
for units 0 and 1 with no floppy in either (new-planc row MHR-FLEMP1); then built test-first.
