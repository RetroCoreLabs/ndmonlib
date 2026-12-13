/*
 * SINTRAN III monitor call error codes
 *
 * Monitor calls return an error number in W1 (I1) with the K flag set.
 *
 * IMPORTANT (radix): the SINTRAN manual's error table lists these in BOTH
 * octal and decimal. Monitor calls return the OCTAL value, but this emulator
 * (and the C# RetroCore emulator) store the DECIMAL value in W1. The names
 * below carry the DECIMAL value; the comment gives the octal for reference.
 *
 * Reference: SINTRAN III Monitor Calls (ND-60.228.2 EN), Appendix A,
 *            "Error Returns from SINTRAN III Background Programs".
 *            NDInsight repository: Developer/MON/Monitor Calls.md
 *
 * Do NOT invent error numbers. Every value here is quoted from that table.
 */

#ifndef MON_ERRORS_H
#define MON_ERRORS_H

/* --- General / file identity ------------------------------------------- */
#define MON_ERR_BAD_FILE_NUMBER        2    /* 002B Bad file number */
#define MON_ERR_END_OF_FILE            3    /* 003B End of file */
#define MON_ERR_NO_SUCH_PAGE          18    /* 022B No such page (random read of an
                                             * unallocated page - distinct from EOF) */
#define MON_ERR_DEVICE_NOT_RESERVED    5    /* 005B Device not reserved */
#define MON_ERR_END_OF_DEVICE         10    /* 012B End of device (timeout) */
#define MON_ERR_TERMINAL_NOT_CONNECTED 0316 /* 316B Terminal line is not connected (TER02;
                                               TTGET and CHERR when FLAGB bit 5LSTA is set) */

/* --- Devices ------------------------------------------------------------ */
#define MON_ERR_NO_SUCH_DEVICE_NAME   24    /* 030B No such device name */
#define MON_ERR_NO_SUCH_LOGICAL_UNIT  27    /* 033B No such logical unit; 16B to device 777B and
                                             * 177777B from an ND-100 program gave it (nd-lang
                                             * tests/moncall M16, ndmonlib BUGS.md M24) */
#define MON_ERR_DEVICE_ALREADY_RESERVED 133 /* 205B Device already reserved */

/* --- File names / versions --------------------------------------------- */
#define MON_ERR_NO_SUCH_FILE_NAME     46    /* 056B No such file name */
#define MON_ERR_AMBIGUOUS_FILE_NAME   47    /* 057B Ambiguous file name */
#define MON_ERR_NO_SUCH_FILE_VERSION  60    /* 074B No such file version */
#define MON_ERR_FILE_ALREADY_EXISTS   62    /* 076B File already exists */

/* --- Pages (221B CreateFile: SINTRAN III VSX/500 L 006-S3FS, nd-lang tests/moncall M221) -- */
#define MON_ERR_NO_CONTIGUOUS_SPACE   55    /* 067B Contiguous space not available; a negative
                                               page count too (MCRFI 115641B) */
#define MON_ERR_NO_MORE_PAGES         61    /* 075B No more pages available for this user
                                               (CUSED 55237B) */

/* --- Users and access (ND-860228.2 EN, the error table of Appendix A) ----- */
#define MON_ERR_NOT_AUTHORIZED        21    /* 025B You are not authorized to do this (44B,
                                             * nd-lang probe MONUS; CLEAR-PASSWORD) */
#define MON_ERR_DIRECTORY_NOT_ENTERED 22    /* 026B DIRECTORY NOT ENTERED (RELEASE-DIRECTORY, lane 2) */
#define MON_ERR_PROTECTED_COMMAND    226    /* 342B Protected command: a command above the
                                             * user's class at the @ prompt (sintranx BUGS S37,
                                             * lane 2 third..sixth.corpus) */
#define MON_ERR_AMBIGUOUS_SUBSYSTEM  227    /* 343B Ambiguous subsystem: a word at @ that shortens
                                             * two reentrant subsystem names (S3CP RECOVER
                                             * 070276B-070306B) */
#define MON_ERR_WRONG_PASSWORD        48    /* 060B Wrong password (241B, MONUS;
                                             * CHANGE-PASSWORD) */
#define MON_ERR_NO_SUCH_USER_MAIN     39    /* 047B No such user name in main directory;
                                             * DELETE-FILE (NOUSR)M70-K:DATA printed it
                                             * (nd-lang tests/moncall M70 case 23) */
#define MON_ERR_NOT_DIRECTORY_ACCESS  56    /* 070B Not directory access; DELETE-FILE of
                                             * another user's file printed it, from LANE2
                                             * and from SYSTEM (M70 case 22) */

/* --- Open state --------------------------------------------------------- */
#define MON_ERR_FILE_TYPE_DEFINED     67    /* 103B File type already defined (SET-TEMPORARY-FILE, 233B) */
#define MON_ERR_NO_SUCH_ACCESS_CODE   68    /* 104B No such access code */
#define MON_ERR_FILE_ALREADY_OPEN     69    /* 105B File already open */
#define MON_ERR_NOT_WRITE_ACCESS      70    /* 106B Not write access */
#define MON_ERR_TOO_MANY_FILES_OPEN   71    /* 107B Attempt to open too many files */
#define MON_ERR_NOT_READ_ACCESS       73    /* 111B Not read access */
#define MON_ERR_OPEN_FOR_WRITE_BY_YOU 78    /* 116B File already opened for write by you */
#define MON_ERR_NOT_DECIMAL           19    /* 023B Not decimal number (CREATE-FILE) */
#define MON_ERR_TOO_LONG_PARAMETER    36    /* 044B Too long parameter */
#define MON_ERR_USER_ALREADY_EXISTS   41    /* 051B User already exists (CREATE-USER) */
#define MON_ERR_NO_SPACE_DEFAULT_DIR  59    /* 073B No space in default directories (CREATE-FILE for
                                             * a user with no pages reserved) */
#define MON_ERR_ILLEGAL_CHARACTER     17    /* 021B Illegal character in parameter */

/* --- Access-mode mismatches (random vs sequential) ---------------------- */
#define MON_ERR_NOT_OPEN_SEQ_WRITE    83    /* 123B Not open for sequential write */
#define MON_ERR_NOT_OPEN_SEQ_READ     84    /* 124B Not open for sequential read */
#define MON_ERR_NOT_OPEN_RAND_WRITE   85    /* 125B Not open for random write */
#define MON_ERR_NOT_OPEN_RAND_READ    86    /* 126B Not open for random read */

/* --- File-number table state -------------------------------------------- */
#define MON_ERR_TOO_MANY_MASS_STORAGE 81    /* 121B Attempt to open too many mass storage files */
#define MON_ERR_FILE_NUMBER_RANGE     87    /* 127B File number out of range */
#define MON_ERR_FILE_NUMBER_IN_USE    88    /* 130B File number already used */
#define MON_ERR_FILE_NOT_OPEN         90    /* 132B No file opened with this number */
#define MON_ERR_NOT_MASS_STORAGE      91    /* 133B Not mass storage file */

/* --- Buffers / transfers ------------------------------------------------ */
#define MON_ERR_NO_BUFFER_SPACE       89    /* 131B No more buffer space */
#define MON_ERR_TRANSFER_ERROR        97    /* 141B Transfer error */

/* --- Blocks / addressing ------------------------------------------------ */
#define MON_ERR_NO_SUCH_BLOCK         99    /* 143B No such block */
#define MON_ERR_ILLEGAL_ADDRESS      107    /* 153B Illegal address reference in monitor call */

/* --- Parameters --------------------------------------------------------- */
#define MON_ERR_MISSING_PARAMETER    111    /* 157B Missing parameter */
#define MON_ERR_ILLEGAL_PARAMETER    124    /* 174B Illegal parameter */
#define MON_ERR_ILLEGAL_DEVICE_TYPE  160    /* 240B Illegal device type; 22B to device 777B,
                                             * 100B and 101B gave it on both CPUs (nd-lang
                                             * probes MONP1, MONP2, MONP4, MC47, MC48;
                                             * ndmonlib BUGS.md M10) */
#define MON_ERR_OBJECT_ENTRY_NOT_USED 167   /* 247B Object entry not used; 215B of an object index
                                             * with no file, a user index with no user and
                                             * directory 1 gave it (nd-lang probe MONWH, lane 2) */
#define MON_ERR_OBJECT_INDEX_TOO_LARGE 197  /* 305B Object index too large; 215B of object 400B
                                             * and 777B gave it (nd-lang probes MONWH, MONWE) */
#define MON_ERR_ODD_BYTE_ADDRESS     516    /* 1004B ODD BYTE ADDRESS (ND-60.136.04A ND-500 Loader
                                             * Monitor, its error table: "returned from file access
                                             * monitor calls"); 117B and 120B with the buffer at
                                             * an odd address gave it (nd-lang probe G120, lane 2) */
#define MON_ERR_ODD_BYTECOUNT        517    /* 1005B ODD BYTECOUNT (ND-60.136.04A ND-500 Loader
                                             * Monitor, its error table); 144B function 0 with
                                             * an odd byte count gave it (probe MC34); so did
                                             * 117B and 120B (nd-lang probe G120, lane 2) */
#define MON_ERR_ODD_LAST_WORD        156    /* 234B ODD NUMBER OF BYTES (RIGHT BYTE IN LAST WORD
                                             * INSIGNIFICANT); 144B function 0 that reached the
                                             * end of a file with an odd number of bytes gave it
                                             * (nd-lang probe G144W cases 15 and 16, lane 2) */
#define MON_ERR_ILLEGAL_SEGMENT_NAME 222    /* 336B ILLEGAL SEGMENT NAME: DEFINE-REENTRANT-PROGRAM of a segment
                                             * name no reentrant segment has (lane 2, nd-lang
                                             * reentrant-other-user-define-lane2-2026-12-13.md) */
#define MON_ERR_NOT_8BIT_CHAR_LENGTH 238    /* 356B NOT 8 BITS CHARACTER LENGTH: 336B function 12B
                                             * (array 1 0) on the 7-bit console of lane 2 (nd-lang
                                             * probe G336P) */
#define MON_ERR_ND500_ILLEGAL_MON_CALL 523  /* 1013B Illegal monitor call number (ND-500 only) */
#define MON_ERR_ND500_MON_CALL_ERROR  515  /* 1003B Error in monitor call (ND-500 only; manual
                                             * Appendix A p. 582); 16B to device 777B, 100B and
                                             * 101B gave it (nd-lang tests/moncall M16, BUGS.md M15) */

#endif /* MON_ERRORS_H */
