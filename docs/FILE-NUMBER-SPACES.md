# File numbers: the ND-100 number and the ND-500 number

SINTRAN III keeps two numbers for a file that an ND-500 program opens. ndmonlib keeps both.

## What SINTRAN III does (L07 carve)

Read in the bytes. The carve is in NDInsight, file
`tools/sintran-segment-carver/versions/L-VSX-500/re/mon-analysis/50B-OpenFile/FILE-NUMBER.md`. MON lane low read
the addresses below again on 2026-12-27.

- **The ND-100 number.** MON 50 takes the first empty slot of the open-file table OPTAB, counting up from 100B
  (FOPEN 067432; 067440 holds `SAA 100`). A close frees the slot at once (FCL1 070013-070014). Every 50B uses this
  number, also one made from an ND-500 program.
- **The ND-500 number.** The ND-500 50B (S3SM5, OPEN 110066, then 5MOPE 102610) opens the file through the ND-100
  MON 50 at 103027 and keeps the answer m in `,B -177` (103046). Then:
  - if the program asked for a number n (not 0), the program gets n (103047-103050 jumps past the search);
  - if it asked for 0, it gets m, as long as the ND-500 table FOPTA does not hold m already (103051-103054,
    103104-103105);
  - else it gets the lowest number from 130B to 177B that FOPTA does not hold (103055-103070). When there is
    none, the code goes to a path at 103071-103103 that has not been measured.
- A number n the ND-500 table holds already is error 130B (FCONV 101110, checked at 102622-102740). FCONV looks
  only in the ND-500 table.

## How ndmonlib keeps them

- `OpenFileEntry` is the ND-100 slot. `nd500_opened` says that an ND-500 50B opened the file. `nd500_number` is the
  number the program uses, when it is not the slot's own number.
- `file_open` (`src/support/mon_file_table.c`) follows the steps above. An ND-500 open that asks for 100B-177B takes
  the lowest free slot and keeps the number asked for. Before this change the number asked for was used as the slot
  itself.
- **Convert once, at the ND-500 entry.** A file or device number that an ND-500 program gives a monitor call is
  turned into the slot by `mon_file_number_nd500`, once, where the call's parameters are read. All later code works
  with slots (ND-100 numbers). It must never turn a slot number again: in the ND-500 space a slot number can be
  another file's program number.
  - The generated ND-500 entries (`tools/gen_mon_calling.py`) convert the fields FileNumber, FileNo and DeviceNumber.
    They do not convert them in the opens 50B, 220B and 235B, where FileNo is the number the program asks for.
  - The hand-written ND-500 entries convert their file argument too: 41B, 74B, 75B, 117B, 120B, 123B, 140B, 217B
    and 327B.
- **ND-100 numbers:**
  - every ND-100 monitor call;
  - every command, including a command an ND-500 program gives through 70B. The PLANC linker gives
    `SET-PERMANENT-OPEN 101B` for the file it knows as 117B (COBOL-85 K01 on m24).
- 2-77B from an ND-500 program works as before, through `mon_file_number_resolve`, because no slot has those numbers.

## Not measured

The list is BUGS.md M241.
