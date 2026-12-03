# User commands and MODE with CR LF - lane 2, 2026-12-03

Lane 2: SINTRAN III VSX/500 L on nd100x (ND-120/CX machine of `lane2-lib.sh`), private copies of `ND5000.IMG`, user LANE2 added with `ndtool --useradd LANE2 6000`. Driven through nd-lang `tools/image/nd-session.sh`. Each block is the raw console bytes after the typed line (Python repr: `\r` CR, `\n` LF). Lines typed end in CR.

## 1. LIST-USERS (SYSTEM and an ordinary user: the same)
Questions: `USER NAME: ` then `OUTPUT FILE: `. A user name given on the line still asks `OUTPUT FILE: ` (`LIST-USERS SYS` -> `OUTPUT FILE: `; `LIST-USERS ,` -> `OUTPUT FILE: `; `LIST-USERS SYS,` -> `OUTPUT FILE: `). Only `,,` (or an answer) goes straight to the list. An empty answer to OUTPUT FILE = the terminal.
LIST-USERS -> 'LIST-USERS\r\nUSER NAME: '
(empty) -> '\r\nOUTPUT FILE: '
(empty) -> '\r\nUSER 0 : PACK-ONE:SYSTEM\r\nUSER 1 : PACK-ONE:FLOPPY-USER\r\n ... USER 9 : PACK-ONE:LANE2\r\n@'
LIST-USERS SYS + empty answer -> '\r\nUSER 0 : PACK-ONE:SYSTEM\r\n@'
LIST-USERS ,, -> the full list, no question
LI-US S,, -> 'USER 0 : PACK-ONE:SYSTEM\r\nUSER 4 : PACK-ONE:SCRATCH\r\n@'
LIST-USERS RT,, -> 'USER 5 : PACK-ONE:RT\r\n@'
LIST-USERS D-U,, -> 'USER 6 : PACK-ONE:DOMAIN-USER\r\n@' (abbreviated by parts)
LIST-USERS FL-U,, -> 'USER 1 : PACK-ONE:FLOPPY-USER\r\n@'
LIST-USERS PACK-ONE:LANE2,, -> 'USER 9 : PACK-ONE:LANE2\r\n@'
LIST-USERS NOSUCHU,, -> 'LIST-USERS NOSUCHU,,\r\n@' (nothing, no error)
LIST-USERS R-W,, -> nothing; LIST-U P,, -> nothing (no match)
An answer to OUTPUT FILE that is not a file: '\r\n\r\nNO SUCH FILE NAME\r\n@'. LIST-USERS shows no page counts; GIVE-USER-SPACE changes nothing in it. Ordinary user: same list (LIST-USERS, T, empty -> '\r\nUSER 8 : PACK-ONE:TEST\r\nUSER 10 : PACK-ONE:TSTF\r\n@').

## 2. CREATE-USER (SYSTEM only)
One question, `USER NAME: `. Done: nothing printed, `\r\n@`. The new user takes the lowest free index (TSTA got 10; after TSTA was deleted, TSTF got 10 again).
CREATE-USER -> 'CREATE-USER\r\nUSER NAME: '
TSTA -> 'TSTA\r\n@'
CREATE-USER TSTA -> '...\r\n\r\nUSER ALREADY EXISTS\r\n@'
CREATE-USER tstb -> '\r\n@' listed as TSTB
CREATE-USER TST_C -> '\r\n\r\nILLEGAL CHARACTER IN PARAMETER\r\n@'
CREATE-USER TST.E -> '\r\n\r\nILLEGAL CHARACTER IN PARAMETER\r\n@'
CREATE-USER ABCDEFGHIJKLMNOPQ (17) -> '\r\n\r\nTOO LONG PARAMETER\r\n@'
CREATE-USER ABCDEFGHIJKLMNOP (16) -> made
CREATE-USER TST-D,X,Y -> made TST-D (more parameters passed over)
CREATE-USER 123 -> made 123
New user (USER-STATISTICS): 0 PAGES USED OUT OF 0 PAGES, public NONE, friend and own READ, WRITE, APPEND, COMMON, DIRECTORY, MAXIMUM NUMBER OF FILES : 256, CREATED time. Ordinary user: CREATE-USER XQ -> '\r\n\r\nYOU ARE NOT AUTHORIZED TO DO THIS\r\n@'; bare CREATE-USER asks USER NAME: first, then the same refusal.

## 3. GIVE-USER-SPACE (SYSTEM only)
Questions USER NAME: , NUMBER OF PAGES: (GIVE-USER-SPACE TSTA, asks only the second). Done: \r\n@. Pages come from the directory's unreserved pages; the number is ADDED to the user's reserve (1, then 0, then 97 gave OUT OF 98 PAGES). Rule (free = unreserved pages): n > free -> NOT SO MUCH SPACE UNRESERVED IN DIRECTORY; else free - n < 2 -> TWO PAGES MUST BE LEFT UNRESERVED. Free 0: 0 gave TWO PAGES; free 2: 3 NOT SO MUCH, 2 TWO PAGES. 99999 and 70000: NOT SO MUCH.
GIVE-USER-SPACE TSTA,100 (free 0) -> '\r\n\r\nNOT SO MUCH SPACE UNRESERVED IN DIRECTORY\r\n@'
GIVE-USER-SPACE TSTA,0 (free 0) -> '\r\n\r\nTWO PAGES MUST BE LEFT UNRESERVED\r\n@'
GIVE-USER-SPACE TSTA, + empty answer -> TWO PAGES MUST BE LEFT UNRESERVED (empty = 0)
GIVE-USER-SPACE TSTA,-1 -> '\r\n\r\nILLEGAL PARAMETER\r\n@'
GIVE-USER-SPACE TSTA,X -> '\r\n\r\nNOT DECIMAL NUMBER\r\n@'
GIVE-USER-SPACE NOSUCHU,1 -> '\r\n\r\nNO SUCH USER NAME IN MAIN DIRECTORY\r\n@'
GIVE-USER-SPACE TST,1 (TSTA,TSTB,TST-D exist) -> '\r\n\r\nAMBIGUOUS USER NAME\r\n@'
GIVE-USER-SPACE TSTA 1 (space) -> same as TSTA,1
TAKE-USER-SPACE LANE2,100 -> \r\n@ (5900 left, free 100). Ordinary user: GIVE-USER-SPACE -> YOU ARE NOT AUTHORIZED TO DO THIS (bare form asks USER NAME: first). USER-STATISTICS asks OUTPUT FILE: even with the name given (not with ",,"). After giving: "              0 PAGES USED OUT OF 98 PAGES\r\n"; after a log in and a file a line "              LAST DATE ENTERED 09.38.23  DECEMBER 16, 1988\r\n" appears and 2 PAGES USED OUT OF 98 PAGES (CREATE-FILE F1:DATA,1 used 2 pages).

## 4. DELETE-USER (SYSTEM only)
One question, USER NAME: . Done: nothing printed, \r\n@; no confirmation question. Reserved pages go back to the unreserved pages; the index is free again.
DELETE-USER + TSTB -> 'DELETE-USER\r\nUSER NAME: ' 'TSTB\r\n@'
DELETE-USER TSTA (98 pages, no files) -> '\r\n@'
DELETE-USER NOSUCHU -> '\r\n\r\nNO SUCH USER NAME IN MAIN DIRECTORY\r\n@'
DELETE-USER TST -> '\r\n\r\nAMBIGUOUS USER NAME\r\n@'
DELETE-USER TST_X -> '\r\n\r\nILLEGAL CHARACTER IN PARAMETER\r\n@'
DELETE-USER 123,X -> deleted (second parameter passed over)
DELETE-USER TSTF (one file) -> '\r\n\r\nUSER HAS FILES\r\n@'
DELETE-USER SYSTEM (logged in, has files) -> '\r\n\r\nUSER HAS FILES\r\n@'
SYSTEM cannot remove another user's file: DELETE-FILE (TSTF)F1:DATA and CREATE-FILE (TSTA)F1:DATA,1 -> NOT DIRECTORY ACCESS. DELETE-USERS-FILES TSTF printed nothing and deleted nothing (bare form asks FILE NAME: ; not followed). After TSTF deleted its own file, DELETE-USER TSTF worked. Ordinary user: DELETE-USER -> YOU ARE NOT AUTHORIZED TO DO THIS (bare form asks USER NAME: first).

## 5. MODE: a program reads from a job whose lines end in CR LF
Probe PRDB (ND-100 MAC, FMAC-1408D, BRF-LINKER-C01): reads bytes from terminal 1 with MON 1, prints each as 6 octal digits and a space, stops at Q. At the terminal AB RETURN Q RETURN: 'A000101 B000102 \r000015 Q000121 \r\n@' (each read byte echoed, CR as CR alone).
MR1 bytes '@CC R1\r\n@PRDB\r\nAB\r\nQ\r\n@CC R1 END\r\n' -> console '\r\n\r\n@CC R1\r\r\n\r\n@PRDB\r\r\nA000101 B000102 \r000015 Q000121 \r\n\r\r\n@CC R1 END\r\r\n\r\n\r\n\r\n@'
MR2 bytes '@CC R2\r@PRDB\rAB\rQ\r@CC R2 END\r' -> the same bytes as MR1
MR3 bytes '@CC R3\r\n@PRDB\r\nA\nB\rQ\r\n@CC R3 END\r\n' -> the same: A000101 B000102 \r000015 Q000121
MODE MR1,"OR1": OR1:SYMB holds (bit 7 cleared) \r\n@CC R1\r\r\n\r\n@PRDB\r\r\nA000101 B000102 \r000015 Q000121 \r\n\r\r\n@CC R1 END\r\r\n\r\n\r\n (the program's output and the echo of its reads go into the output file too).
Read: the program never gets the LF; the LF is not echoed. What a program reads is echoed as it is read. The rest of a line the program did not read becomes an empty command line (\r\r\n), then the job goes on. The \r\n before it is printed at the program's end.

## 6. Not measured
DELETE-USER of a user logged in on another terminal; CREATE-USER with 256 slots used; GIVE-USER-SPACE on another directory; DELETE-USERS-FILES in full; a program reading past the end of a CR LF job file.
