# MON Call Implementation Status

> **Auto-generated** by `tools/generate_mon_status.py`. Do not edit by hand - regenerate with:
> ```bash
> python3 tools/generate_mon_status.py
> ```

Generated: 2026-12-25

Status is taken from the authoritative registration table in `src/core/mon_registry.c` (the status the dispatcher acts on at runtime), cross-checked against each handler's C source.

## Summary

| Status | Count | Share |
|--------|-------|-------|
| Validated | 32 | 13.1% |
| In progress | 113 | 46.3% |
| Stub | 99 | 40.6% |
| **Total** | **244** | 100% |

Status values:

- **Validated** - registered `MON_STATUS_VALIDATED`: tested and working.
- **In progress** - registered `MON_STATUS_IN_PROGRESS`: partly implemented.
- **Stub** - registered `MON_STATUS_NOT_IMPLEMENTED`: the dispatcher in `src/core/mon_dispatch.c` returns not-implemented without calling the handler.

Table columns:

- **MON** - monitor call number in octal (the `B` suffix means octal).
- **Name** - the call's name in the manual *SINTRAN III Monitor Calls* (ND-860228.2 EN), with its short mnemonic in parentheses.
- **Status** - see above.
- **Code lines** - number of lines in the handler's `.c` file that are neither blank nor comment lines. It includes `#include` lines, declarations and braces, so it is only a rough size: the stubs have 5 to 15, and it says nothing about whether the code is correct.
- **Handler** - the C function; its source is `src/handlers/<Handler>.c`.
- **Notes** - problems the generator found by comparing the registered status with the handler source.

## Mismatches (need attention)

Handlers whose registered status disagrees with their source (e.g. real code still registered as a stub, so the dispatcher never runs it):

| MON | Name | Status | Code lines | Handler | Notes |
|-----|------|--------|------------|---------|-------|
| `77B` | SetStartBlock (SETBL) | Stub | 38 | `mon_77B_SetStartBlock` | MISMATCH: registered NOT_IMPLEMENTED but handler has real code (38 code lines) - dispatcher skips it, so the code never runs |

## Built for the ND-100 only, not registered - 3

Calls with an ND-100 calling form (`src/core/mon_calling_gen.c`) and no registry entry, because they have no ND-500 form. The call log names them from the calling table.

| MON | Name | Source |
|-----|------|--------|
| `205B` | Debug | `src/handlers/mon_205B_Debug.c` |
| `331B` | DiskMirroring | `src/handlers/mon_331B_DiskMirroring.c` |
| `342B` | UELAMUFunction | `src/handlers/mon_342B_UELAMUFunction.c` |

## Validated - 32

| MON | Name | Status | Code lines | Handler | Notes |
|-----|------|--------|------------|---------|-------|
| `0B` | ExitFromProgram (LEAVE) | Validated | 62 | `mon_0B_ExitFromProgram` |  |
| `4B` | SetBreak (BRKM) | Validated | 38 | `mon_4B_SetBreak` |  |
| `11B` | GetBasicTime (TIME) | Validated | 16 | `mon_11B_GetBasicTime` |  |
| `12B` | SetCommandBuffer (SETCM) | Validated | 37 | `mon_12B_SetCommandBuffer` |  |
| `13B` | ClearInBuffer (CIBUF) | Validated | 42 | `mon_13B_ClearInBuffer` |  |
| `30B` | GetOwnRTAddress (GETRT) | Validated | 24 | `mon_30B_GetOwnRTAddress` |  |
| `32B` | OutMessage (MSG) | Validated | 48 | `mon_32B_OutMessage` |  |
| `45B` | GetTypeRing (GTYPR) | Validated | 61 | `mon_45B_GetTypeRing` |  |
| `100B` | StartRTProgram (RT) | Validated | 26 | `mon_100B_StartRTProgram` |  |
| `113B` | GetCurrentTime (CLOCK) | Validated | 31 | `mon_113B_GetCurrentTime` |  |
| `122B` | ReserveResource (RESRV) | Validated | 241 | `mon_122B_ReserveResource` |  |
| `143B` | ExecutionInfo (RSIO) | Validated | 50 | `mon_143B_ExecutionInfo` |  |
| `206B` | TerminationHandling (EDTRM) | Validated | 49 | `mon_206B_TerminationHandling` |  |
| `230B` | GetEscLocalChars (MGDAE) | Validated | 31 | `mon_230B_GetEscLocalChars` |  |
| `242B` | OldUser (RUSCN) | Validated | 24 | `mon_242B_OldUser` |  |
| `255B` | PIOCFunction (PIOCM) | Validated | 25 | `mon_255B_PIOCFunction` |  |
| `256B` | FullFileName (DEABF) | Validated | 334 | `mon_256B_FullFileName` |  |
| `257B` | OpenFileInfo (FOPEN) | Validated | 242 | `mon_257B_OpenFileInfo` |  |
| `260B` | UserControl (USCNT) | Validated | 18 | `mon_260B_UserControl` |  |
| `262B` | GetSystemInfo (CPUST) | Validated | 50 | `mon_262B_GetSystemInfo` |  |
| `277B` | DisableLocal (DLOFU) | Validated | 19 | `mon_277B_DisableLocal` |  |
| `307B` | TerminalNoWait (TNOWAI) | Validated | 38 | `mon_307B_TerminalNoWait` |  |
| `310B` | In8AndFlag (TBIN8) | Validated | 117 | `mon_310B_In8AndFlag` |  |
| `312B` | CheckMonCall (MOINF) | Validated | 21 | `mon_312B_CheckMonCall` |  |
| `313B` | InBufferState (IBRISZ) | Validated | 75 | `mon_313B_InBufferState` |  |
| `320B` | UELogin (UELOG) | Validated | 13 | `mon_320B_UELogin` |  |
| `322B` | GetSegmentNo (GSGNO) | Validated | 31 | `mon_322B_GetSegmentNo` |  |
| `332B` | TerminalLineInfo (TREPP) | Validated | 43 | `mon_332B_TerminalLineInfo` |  |
| `413B` | FileNotAsSegment (FSCDNT) | Validated | 70 | `mon_413B_FileNotAsSegment` |  |
| `422B` | GetScratchSegment (GSWSP) | Validated | 41 | `mon_422B_GetScratchSegment` |  |
| `503B` | InputString (DVINST) | Validated | 320 | `mon_503B_InputString` |  |
| `504B` | OutputString (DVOUTS) | Validated | 159 | `mon_504B_OutputString` |  |

## In progress - 113

| MON | Name | Status | Code lines | Handler | Notes |
|-----|------|--------|------------|---------|-------|
| `1B` | InByte (INBT) | In progress | 281 | `mon_1B_InByte` |  |
| `2B` | OutByte (OUTBT) | In progress | 127 | `mon_2B_OutByte` |  |
| `3B` | SetEcho (ECHOM) | In progress | 43 | `mon_3B_SetEcho` |  |
| `5B` | ReadScratchFile (RDISK) | In progress | 14 | `mon_5B_ReadScratchFile` |  |
| `6B` | WriteScratchFile (WDISK) | In progress | 21 | `mon_6B_WriteScratchFile` |  |
| `7B` | ReadBlock (RPAGE) | In progress | 36 | `mon_7B_ReadBlock` | stale 'AUTO-GENERATED STUB' header comment (handler is implemented; comment can be removed) |
| `10B` | WriteBlock (WPAGE) | In progress | 36 | `mon_10B_WriteBlock` | stale 'AUTO-GENERATED STUB' header comment (handler is implemented; comment can be removed) |
| `14B` | ClearOutBuffer (COBUF) | In progress | 19 | `mon_14B_ClearOutBuffer` |  |
| `15B` | SETUP (SETUP) | In progress | 25 | `mon_15B_SETUP` |  |
| `16B` | GetTerminalType (MGTTY) | In progress | 54 | `mon_16B_GetTerminalType` |  |
| `17B` | SetTerminalType (MSTTY) | In progress | 65 | `mon_17B_SetTerminalType` |  |
| `20B` | WCI (WCI) | In progress | 43 | `mon_20B_WCI` |  |
| `21B` | InUpTo8Bytes (M8INB) | In progress | 82 | `mon_21B_InUpTo8Bytes` |  |
| `22B` | OutUpTo8Bytes (M8OUT) | In progress | 71 | `mon_22B_OutUpTo8Bytes` |  |
| `24B` | Out8Bytes (B8OUT) | In progress | 106 | `mon_24B_Out8Bytes` |  |
| `25B` | SetPosition (-) | In progress | 34 | `mon_25B_SetPosition` |  |
| `27B` | GetRTDescr (RTDSC) | In progress | 112 | `mon_27B_GetRTDescr` |  |
| `35B` | OutNumber (IOUT) | In progress | 93 | `mon_35B_OutNumber` |  |
| `36B` | NoWaitSwitch (NOWT) | In progress | 38 | `mon_36B_NoWaitSwitch` |  |
| `41B` | ReadObjectEntry (ROBJE) | In progress | 89 | `mon_41B_ReadObjectEntry` |  |
| `42B` | OpenFromBuffer (-) | In progress | 42 | `mon_42B_OpenFromBuffer` |  |
| `43B` | CloseFile (CLOSE) | In progress | 64 | `mon_43B_CloseFile` |  |
| `44B` | GetUserEntry (RUSER) | In progress | 61 | `mon_44B_GetUserEntry` |  |
| `50B` | OpenFile (OPEN) | In progress | 229 | `mon_50B_OpenFile` |  |
| `52B` | TerminalMode (TERMO) | In progress | 52 | `mon_52B_TerminalMode` |  |
| `54B` | DeleteFile (MDLFI) | In progress | 67 | `mon_54B_DeleteFile` |  |
| `56B` | SetUserParam (PASET) | In progress | 13 | `mon_56B_SetUserParam` |  |
| `57B` | GetUserParam (PAGET) | In progress | 13 | `mon_57B_GetUserParam` |  |
| `60B` | N500M (N500M) | In progress | 407 | `mon_60B_N500M` |  |
| `62B` | GetBytesInFile (RMAX) | In progress | 27 | `mon_62B_GetBytesInFile` |  |
| `64B` | WarningMessage (ERMSG) | In progress | 22 | `mon_64B_WarningMessage` |  |
| `65B` | ErrorMessage (QERMS) | In progress | 355 | `mon_65B_ErrorMessage` |  |
| `66B` | InBufferSpace (ISIZE) | In progress | 40 | `mon_66B_InBufferSpace` |  |
| `67B` | OutBufferSpace (OSIZE) | In progress | 34 | `mon_67B_OutBufferSpace` |  |
| `70B` | CallCommand (COMMND) | In progress | 100 | `mon_70B_CallCommand` |  |
| `71B` | DisableEscape (DESCF) | In progress | 21 | `mon_71B_DisableEscape` |  |
| `72B` | EnableEscape (EESCF) | In progress | 21 | `mon_72B_EnableEscape` |  |
| `73B` | SetMaxBytes (SMAX) | In progress | 47 | `mon_73B_SetMaxBytes` |  |
| `74B` | SetStartByte (SETBT) | In progress | 63 | `mon_74B_SetStartByte` |  |
| `75B` | GetStartByte (REABT) | In progress | 23 | `mon_75B_GetStartByte` |  |
| `76B` | SetBlockSize (SETBS) | In progress | 42 | `mon_76B_SetBlockSize` |  |
| `104B` | SuspendProgram (HOLD) | In progress | 107 | `mon_104B_SuspendProgram` |  |
| `105B` | StopRTProgram (ABORT) | In progress | 45 | `mon_105B_StopRTProgram` |  |
| `111B` | SetClock (UPDAT) | In progress | 34 | `mon_111B_SetClock` |  |
| `114B` | GetTimeUsed (TUSED) | In progress | 29 | `mon_114B_GetTimeUsed` |  |
| `117B` | ReadFromFile (RFILE) | In progress | 209 | `mon_117B_ReadFromFile` |  |
| `120B` | WriteToFile (WFILE) | In progress | 180 | `mon_120B_WriteToFile` |  |
| `123B` | ReleaseResource (RELES) | In progress | 62 | `mon_123B_ReleaseResource` |  |
| `124B` | ForceReserve (PRSRV) | In progress | 69 | `mon_124B_ForceReserve` |  |
| `125B` | ForceRelease (PRLRS) | In progress | 35 | `mon_125B_ForceRelease` |  |
| `133B` | ExitFromSegment (MEXIT) | In progress | 24 | `mon_133B_ExitFromSegment` | stale 'AUTO-GENERATED STUB' header comment (handler is implemented; comment can be removed) |
| `134B` | ExitRTProgram (RTEXT) | In progress | 22 | `mon_134B_ExitRTProgram` |  |
| `135B` | WaitForRestart (RTWT) | In progress | 41 | `mon_135B_WaitForRestart` |  |
| `136B` | EnableRTStart (RTON) | In progress | 18 | `mon_136B_EnableRTStart` |  |
| `137B` | DisableRTStart (RTOFF) | In progress | 18 | `mon_137B_DisableRTStart` |  |
| `140B` | ReservationInfo (WHDEV) | In progress | 85 | `mon_140B_ReservationInfo` |  |
| `142B` | ToErrorDevice (ERMON) | In progress | 31 | `mon_142B_ToErrorDevice` |  |
| `144B` | DeviceFunction (MAGTP) | In progress | 248 | `mon_144B_DeviceFunction` |  |
| `151B` | GetRTAddress (GRTDA) | In progress | 50 | `mon_151B_GetRTAddress` |  |
| `152B` | GetRTName (GRTNA) | In progress | 59 | `mon_152B_GetRTName` |  |
| `162B` | OutString (OUTST) | In progress | 104 | `mon_162B_OutString` |  |
| `164B` | SaveSegment (WSEG) | In progress | 18 | `mon_164B_SaveSegment` |  |
| `167B` | AttachSegment (REENT) | In progress | 27 | `mon_167B_AttachSegment` |  |
| `200B` | XMSGFunction (XMSG) | In progress | 939 | `mon_200B_XMSGFunction` |  |
| `201B` | HDLCfunction (MHDLC) | In progress | 34 | `mon_201B_HDLCfunction` | stale 'AUTO-GENERATED STUB' header comment (handler is implemented; comment can be removed) |
| `212B` | ReentrantSegment (SREEN) | In progress | 15 | `mon_212B_ReentrantSegment` |  |
| `213B` | GetDirUserIndexes (MUIDI) | In progress | 66 | `mon_213B_GetDirUserIndexes` |  |
| `214B` | GetUserName (GUSNA) | In progress | 81 | `mon_214B_GetUserName` |  |
| `215B` | GetObjectEntry (DROBJ) | In progress | 29 | `mon_215B_GetObjectEntry` |  |
| `217B` | GetAllFileIndexes (GUIOI) | In progress | 63 | `mon_217B_GetAllFileIndexes` |  |
| `220B` | DirectOpen (DOPEN) | In progress | 36 | `mon_220B_DirectOpen` |  |
| `221B` | CreateFile (CRALF) | In progress | 82 | `mon_221B_CreateFile` |  |
| `227B` | SetEscLocalChars (MSDAE) | In progress | 25 | `mon_227B_SetEscLocalChars` |  |
| `232B` | RenameFile (MRNFI) | In progress | 58 | `mon_232B_RenameFile` |  |
| `233B` | SetTemporaryFile (STEFI) | In progress | 46 | `mon_233B_SetTemporaryFile` |  |
| `235B` | ScratchOpen (SCROP) | In progress | 22 | `mon_235B_ScratchOpen` |  |
| `236B` | SetPermanentOpen (SPERD) | In progress | 23 | `mon_236B_SetPermanentOpen` |  |
| `237B` | SetFileAccess (SFACC) | In progress | 93 | `mon_237B_SetFileAccess` |  |
| `241B` | NewUser (SUSCN) | In progress | 92 | `mon_241B_NewUser` |  |
| `243B` | GetDirNameIndex (FDINA) | In progress | 85 | `mon_243B_GetDirNameIndex` |  |
| `244B` | GetDirEntry (GDIEN) | In progress | 57 | `mon_244B_GetDirEntry` |  |
| `245B` | GetNameEntry (GNAEN) | In progress | 79 | `mon_245B_GetNameEntry` |  |
| `250B` | GetDefaultDir (FDFDI) | In progress | 48 | `mon_250B_GetDefaultDir` |  |
| `254B` | GetErrorDevice (GERDV) | In progress | 38 | `mon_254B_GetErrorDevice` |  |
| `263B` | GetDeviceType (GDEVT) | In progress | 85 | `mon_263B_GetDeviceType` |  |
| `267B` | TimeOut (TMOUT) | In progress | 112 | `mon_267B_TimeOut` |  |
| `273B` | GetFileName (MGFIL) | In progress | 40 | `mon_273B_GetFileName` |  |
| `274B` | GetFileIndexes (FOBJN) | In progress | 48 | `mon_274B_GetFileIndexes` |  |
| `276B` | EnableLocal (ELOFU) | In progress | 19 | `mon_276B_EnableLocal` |  |
| `300B` | SetEscapeHandling (EUSEL) | In progress | 18 | `mon_300B_SetEscapeHandling` |  |
| `301B` | StopEscapeHandling (DUSEL) | In progress | 16 | `mon_301B_StopEscapeHandling` |  |
| `302B` | OnEscLocalFunction (ELON) | In progress | 36 | `mon_302B_OnEscLocalFunction` |  |
| `303B` | OffEscLocalFunction (ELOFF) | In progress | 19 | `mon_303B_OffEscLocalFunction` |  |
| `306B` | GetTerminalMode (GTMOD) | In progress | 46 | `mon_306B_GetTerminalMode` |  |
| `315B` | LAMUFunction (MLAMU) | In progress | 102 | `mon_315B_LAMUFunction` |  |
| `317B` | ExecuteCommand (UECOM) | In progress | 108 | `mon_317B_ExecuteCommand` |  |
| `321B` | UEAdministrator (UEADM) | In progress | 422 | `mon_321B_UEAdministrator` |  |
| `323B` | SegmentOverlay (SPLRE) | In progress | 339 | `mon_323B_SegmentOverlay` |  |
| `325B` | BatchModeEcho (MBECH) | In progress | 77 | `mon_325B_BatchModeEcho` |  |
| `327B` | FileSystemFunction (FSMTY) | In progress | 209 | `mon_327B_FileSystemFunction` |  |
| `330B` | TerminalStatus (TERST) | In progress | 33 | `mon_330B_TerminalStatus` |  |
| `334B` | GetErrorMessage (GETXM) | In progress | 127 | `mon_334B_GetErrorMessage` |  |
| `336B` | Terminal (IOMTY) | In progress | 243 | `mon_336B_Terminal` |  |
| `343B` | Configuration (CONFG) | In progress | 233 | `mon_343B_Configuration` |  |
| `347B` | NucleusFunction (NUCL) | In progress | 13 | `mon_347B_NucleusFunction` |  |
| `400B` | ErrorReturn (MACROE) | In progress | 14 | `mon_400B_ErrorReturn` |  |
| `405B` | SwitchUserBreak (USTRK) | In progress | 14 | `mon_405B_SwitchUserBreak` |  |
| `412B` | FileAsSegment (FSCNT) | In progress | 84 | `mon_412B_FileAsSegment` |  |
| `416B` | SaveND500Segment (WSEGN) | In progress | 30 | `mon_416B_SaveND500Segment` |  |
| `421B` | GetActiveSegment (GASGM) | In progress | 135 | `mon_421B_GetActiveSegment` |  |
| `511B` | DeviceInputOutput (DVIO) | In progress | 67 | `mon_511B_DVIO` |  |
| `512B` | XMSGCallA (A5XMSG) | In progress | 6 | `mon_512B_XMSGCallA` |  |
| `513B` | XMSGCallB (B5XMSG) | In progress | 6 | `mon_513B_XMSGCallB` |  |

## Stub - 99

| MON | Name | Status | Code lines | Handler | Notes |
|-----|------|--------|------------|---------|-------|
| `23B` | In8Bytes (B8INB) | Stub | 6 | `mon_23B_In8Bytes` |  |
| `26B` | GetLastByte (LASTC) | Stub | 6 | `mon_26B_GetLastByte` |  |
| `31B` | IOInstruction (EXIOX) | Stub | 7 | `mon_31B_IOInstruction` |  |
| `33B` | AltPageTable (ALTON) | Stub | 6 | `mon_33B_AltPageTable` |  |
| `34B` | NormalPageTable (ALTOFF) | Stub | 5 | `mon_34B_NormalPageTable` |  |
| `37B` | ReadADChannel (AIRDW) | Stub | 7 | `mon_37B_ReadADChannel` |  |
| `40B` | CloseSpoolingFile (SPCLO) | Stub | 9 | `mon_40B_CloseSpoolingFile` |  |
| `53B` | GetSegmentEntry (RSEGM) | Stub | 6 | `mon_53B_GetSegmentEntry` |  |
| `55B` | GetSpoolingEntry (RSQPE) | Stub | 6 | `mon_55B_GetSpoolingEntry` |  |
| `61B` | MemoryAllocation (FIXC5) | Stub | 6 | `mon_61B_MemoryAllocation` |  |
| `63B` | In4x2Bytes (B41NW) | Stub | 6 | `mon_63B_In4x2Bytes` |  |
| `77B` | SetStartBlock (SETBL) | Stub | 38 | `mon_77B_SetStartBlock` | MISMATCH: registered NOT_IMPLEMENTED but handler has real code (38 code lines) - dispatcher skips it, so the code never runs |
| `101B` | DelayStart (SET) | Stub | 8 | `mon_101B_DelayStart` |  |
| `102B` | StartupTime (ABSET) | Stub | 9 | `mon_102B_StartupTime` |  |
| `103B` | StartupInterval (INTV) | Stub | 8 | `mon_103B_StartupInterval` |  |
| `106B` | StartOnInterrupt (CONCT) | Stub | 7 | `mon_106B_StartOnInterrupt` |  |
| `107B` | NoInterruptStart (DSCNT) | Stub | 6 | `mon_107B_NoInterruptStart` |  |
| `110B` | SetRTPriority (PRIOR) | Stub | 7 | `mon_110B_SetRTPriority` |  |
| `112B` | AdjustClock (CLADJ) | Stub | 7 | `mon_112B_AdjustClock` |  |
| `115B` | FixScattered (FIX) | Stub | 6 | `mon_115B_FixScattered` |  |
| `116B` | UnfixSegment (UNFIX) | Stub | 6 | `mon_116B_UnfixSegment` |  |
| `121B` | AwaitFileTransfer (WAITF) | Stub | 7 | `mon_121B_AwaitFileTransfer` |  |
| `126B` | ExactDelayStart (DSET) | Stub | 7 | `mon_126B_ExactDelayStart` |  |
| `127B` | ExactStartup (DABST) | Stub | 7 | `mon_127B_ExactStartup` |  |
| `130B` | ExactInterval (DINTV) | Stub | 7 | `mon_130B_ExactInterval` |  |
| `131B` | DataTransfer (ABSTR) | Stub | 10 | `mon_131B_DataTransfer` |  |
| `132B` | JumpToSegment (MCALL) | Stub | 7 | `mon_132B_JumpToSegment` |  |
| `141B` | DeviceControl (IOSET) | Stub | 9 | `mon_141B_DeviceControl` |  |
| `146B` | PrivInstruction (IPRIV) | Stub | 6 | `mon_146B_PrivInstruction` |  |
| `147B` | CAMACFunction (CAMAC) | Stub | 10 | `mon_147B_CAMACFunction` |  |
| `150B` | CAMACGLRegister (GL) | Stub | 7 | `mon_150B_CAMACGLRegister` |  |
| `153B` | CAMACIOInstruction (IOXN) | Stub | 7 | `mon_153B_CAMACIOInstruction` |  |
| `154B` | AssignCAMACLAM (ASSIG) | Stub | 8 | `mon_154B_AssignCAMACLAM` |  |
| `155B` | GraphicFunction (GRAPH) | Stub | 10 | `mon_155B_GraphicFunction` |  |
| `157B` | SegmentToPageTable (ENTSG) | Stub | 9 | `mon_157B_SegmentToPageTable` |  |
| `160B` | FixContiguous (FIXC) | Stub | 7 | `mon_160B_FixContiguous` |  |
| `161B` | InString (INSTR) | Stub | 8 | `mon_161B_InString` |  |
| `165B` | GetInRegisters (DIW) | Stub | 8 | `mon_165B_GetInRegisters` |  |
| `170B` | UserDef0 (US0) | Stub | 5 | `mon_170B_UserDef0` |  |
| `171B` | UserDef1 (US1) | Stub | 5 | `mon_171B_UserDef1` |  |
| `172B` | UserDef2 (US2) | Stub | 5 | `mon_172B_UserDef2` |  |
| `173B` | UserDef3 (US3) | Stub | 5 | `mon_173B_UserDef3` |  |
| `174B` | UserDef4 (US4) | Stub | 5 | `mon_174B_UserDef4` |  |
| `175B` | UserDef5 (US5) | Stub | 5 | `mon_175B_UserDef5` |  |
| `176B` | UserDef6 (US6) | Stub | 5 | `mon_176B_UserDef6` |  |
| `177B` | UserDef7 (US7) | Stub | 5 | `mon_177B_UserDef7` |  |
| `207B` | GetErrorInfo (RERRP) | Stub | 5 | `mon_207B_GetErrorInfo` |  |
| `216B` | SetObjectEntry (DWOBJ) | Stub | 10 | `mon_216B_SetObjectEntry` |  |
| `222B` | GetAddressArea (GBSIZ) | Stub | 12 | `mon_222B_GetAddressArea` |  |
| `231B` | ExpandFile (EXPFI) | Stub | 7 | `mon_231B_ExpandFile` |  |
| `234B` | SetPeripheralName (SPEFI) | Stub | 7 | `mon_234B_SetPeripheralName` |  |
| `240B` | AppendSpooling (APSPE) | Stub | 9 | `mon_240B_AppendSpooling` |  |
| `246B` | ReserveDir (REDIR) | Stub | 6 | `mon_246B_ReserveDir` |  |
| `247B` | ReleaseDir (RLDIR) | Stub | 6 | `mon_247B_ReleaseDir` |  |
| `251B` | CopyPage (COPAG) | Stub | 9 | `mon_251B_CopyPage` |  |
| `252B` | BackupClose (BCLOS) | Stub | 7 | `mon_252B_BackupClose` |  |
| `253B` | NewFileVersion (CRALN) | Stub | 8 | `mon_253B_NewFileVersion` |  |
| `270B` | ReadDiskPage (RDPAG) | Stub | 8 | `mon_270B_ReadDiskPage` |  |
| `271B` | WriteDiskPage (WDPAG) | Stub | 9 | `mon_271B_WriteDiskPage` |  |
| `272B` | DeletePage (DELPG) | Stub | 8 | `mon_272B_DeletePage` |  |
| `275B` | SetTerminalName (STRFI) | Stub | 6 | `mon_275B_SetTerminalName` |  |
| `311B` | WriteDirEntry (WDIEN) | Stub | 7 | `mon_311B_WriteDirEntry` |  |
| `314B` | DefaultRemoteSystem (SRUSI) | Stub | 9 | `mon_314B_DefaultRemoteSystem` |  |
| `316B` | SetRemoteAccess (SRLMO) | Stub | 6 | `mon_316B_SetRemoteAccess` |  |
| `324B` | OctobusFunction (OCTIO) | Stub | 8 | `mon_324B_OctobusFunction` |  |
| `326B` | LogInStart (MLOGI) | Stub | 11 | `mon_326B_LogInStart` |  |
| `333B` | DMAFunction (UDMA) | Stub | 9 | `mon_333B_DMAFunction` |  |
| `335B` | TransferData (EXABS) | Stub | 10 | `mon_335B_TransferData` |  |
| `337B` | ChangeSegment (SPCHG) | Stub | 5 | `mon_337B_ChangeSegment` |  |
| `340B` | ReadSystemRecord (RSREC) | Stub | 8 | `mon_340B_ReadSystemRecord` |  |
| `341B` | SegmentFunction (SGMTY) | Stub | 10 | `mon_341B_SegmentFunction` |  |
| `401B` | DisAssemble (DISASS) | Stub | 7 | `mon_401B_DisAssemble` |  |
| `402B` | GetInputFlags (RFLAG) | Stub | 5 | `mon_402B_GetInputFlags` |  |
| `403B` | SetOutputFlags (WFLAG) | Stub | 6 | `mon_403B_SetOutputFlags` |  |
| `404B` | FixIOArea (IOFIX) | Stub | 7 | `mon_404B_FixIOArea` |  |
| `406B` | AccessRTCommon (RWRTC) | Stub | 9 | `mon_406B_AccessRTCommon` |  |
| `410B` | FixInMemory (FIXMEM) | Stub | 9 | `mon_410B_FixInMemory` |  |
| `411B` | MemoryUnfix (UNFIXM) | Stub | 6 | `mon_411B_MemoryUnfix` |  |
| `414B` | BCNAFCAMAC (BCNAF) | Stub | 8 | `mon_414B_BCNAFCAMAC` |  |
| `415B` | BCNAF1CAMAC (BCNAF1) | Stub | 8 | `mon_415B_BCNAF1CAMAC` |  |
| `417B` | MaxPagesInMemory (MXPISG) | Stub | 8 | `mon_417B_MaxPagesInMemory` |  |
| `420B` | GetUserRegisters (GRBLK) | Stub | 5 | `mon_420B_GetUserRegisters` |  |
| `423B` | CopyCapability (CAPCOP) | Stub | 10 | `mon_423B_CopyCapability` |  |
| `424B` | ClearCapability (CAPCLE) | Stub | 7 | `mon_424B_ClearCapability` |  |
| `425B` | SetProcessName (SPRNAM) | Stub | 6 | `mon_425B_SetProcessName` |  |
| `426B` | GetProcessNo (GPRNAM) | Stub | 6 | `mon_426B_GetProcessNo` |  |
| `427B` | GetOwnProcessInfo (GPRNME) | Stub | 5 | `mon_427B_GetOwnProcessInfo` |  |
| `430B` | TranslateAddress (ADR100) | Stub | 6 | `mon_430B_TranslateAddress` |  |
| `431B` | AwaitTransfer (MWAITF) | Stub | 7 | `mon_431B_AwaitTransfer` |  |
| `435B` | ForceTrap (PRT) | Stub | 7 | `mon_435B_ForceTrap` |  |
| `436B` | SetND500Param (5PASET) | Stub | 6 | `mon_436B_SetND500Param` |  |
| `437B` | GetND500Param (5PAGET) | Stub | 5 | `mon_437B_GetND500Param` |  |
| `440B` | Attach500Segment (AT5SGM) | Stub | 15 | `mon_440B_Attach500Segment` |  |
| `500B` | StartProcess (STARTP) | Stub | 6 | `mon_500B_StartProcess` |  |
| `501B` | StopProcess (STOPPR) | Stub | 5 | `mon_501B_StopProcess` |  |
| `502B` | SwitchProcess (SWITCHP) | Stub | 6 | `mon_502B_SwitchProcess` |  |
| `505B` | GetTrapReason (GERRCOD) | Stub | 5 | `mon_505B_GetTrapReason` |  |
| `507B` | SetProcessPriority (SPRIO) | Stub | 6 | `mon_507B_SetProcessPriority` |  |
| `514B` | ND500TimeOut (5TMOUT) | Stub | 7 | `mon_514B_ND500TimeOut` |  |

