/*
 * mon_error_text.c - the text SINTRAN III prints for an error code (64B WarningMessage, and the
 * refusals a command prints, mon_command.c).
 *
 * Measured, not taken from the manual: nd-lang tools/image/nd100-probes/MONPB.MAC called 64B
 * for every code 1 to 377B from an ND-100 program under SINTRAN III VSX/500 L on nd100x (lane 2,
 * 2026-11-30), and MONPC called it for 0, 400B and 177777B. metadata/sintran_error_texts.txt
 * holds the texts as printed; test/unit/test_command.c checks this table against it. The codes
 * above 377B: metadata/sintran_error_texts_high.txt (nd-lang probes MONRF, MONRG, MONRE, lane 2,
 * 2026-12-11), compiled in from mon_error_text_high.inc.
 */

#include "ndmon/mon_error_text.h"
#include "ndmon/mon_terminal_state.h"
#include "ndmon/mon_session.h"

#include <stdio.h>

/* NULL: a code SINTRAN III has no text for; it prints "<code in octal, 7 wide>" ERROR CODE
 * OUTSIDE RANGE (MONPB: 1, 6, 10B, 11B, 13B to 20B). */
static const char* const error_texts[0400] = {
    [01] = NULL,   /* "      1" ERROR CODE OUTSIDE RANGE */
    [02] = "BAD FILE NUMBER",
    [03] = "END OF FILE",
    [04] = "CARD READER ERROR (CARD READ)",
    [05] = "DEVICE NOT RESERVED",
    [06] = NULL,   /* "      6" ERROR CODE OUTSIDE RANGE */
    [07] = "CARD READER ERROR (CARD NOT READ)",
    [010] = NULL,   /* "     10" ERROR CODE OUTSIDE RANGE */
    [011] = NULL,   /* "     11" ERROR CODE OUTSIDE RANGE */
    [012] = "END OF DEVICE (TIMEOUT)",
    [013] = NULL,   /* "     13" ERROR CODE OUTSIDE RANGE */
    [014] = NULL,   /* "     14" ERROR CODE OUTSIDE RANGE */
    [015] = NULL,   /* "     15" ERROR CODE OUTSIDE RANGE */
    [016] = NULL,   /* "     16" ERROR CODE OUTSIDE RANGE */
    [017] = NULL,   /* "     17" ERROR CODE OUTSIDE RANGE */
    [020] = NULL,   /* "     20" ERROR CODE OUTSIDE RANGE */
    [021] = "ILLEGAL CHARACTER IN PARAMETER",
    [022] = "NO SUCH PAGE",
    [023] = "NOT DECIMAL NUMBER",
    [024] = "NOT OCTAL NUMBER",
    [025] = "YOU ARE NOT AUTHORIZED TO DO THIS",
    [026] = "DIRECTORY NOT ENTERED",
    [027] = "AMBIGUOUS DIRECTORY NAME",
    [030] = "NO SUCH DEVICE NAME",
    [031] = "AMBIGUOUS DEVICE NAME",
    [032] = "DIRECTORY ENTERED",
    [033] = "NO SUCH LOGICAL UNIT",
    [034] = "UNIT OCCUPIED",
    [035] = "MASTER BLOCK TRANSFER ERROR",
    [036] = "BIT-FILE TRANSFER ERROR",
    [037] = "NO MORE TRACKS AVAILABLE",
    [040] = "DIRECTORY NOT ON SPECIFIED UNIT",
    [041] = "FILES OPEN ON THIS DIRECTORY",
    [042] = "MAIN DIRECTORY NOT LAST ONE RELEASED",
    [043] = "NO MAIN DIRECTORY",
    [044] = "TOO LONG PARAMETER",
    [045] = "AMBIGUOUS USER NAME",
    [046] = "NO SUCH USER NAME",
    [047] = "NO SUCH USER NAME IN MAIN DIRECTORY",
    [050] = "ATTEMPT TO CREATE TOO MANY USERS",
    [051] = "USER ALREADY EXISTS",
    [052] = "USER HAS FILES",
    [053] = "USER IS ENTERED",
    [054] = "NOT SO MUCH SPACE UNRESERVED IN DIRECTORY",
    [055] = "RESERVED SPACE ALREADY USED",
    [056] = "NO SUCH FILE NAME",
    [057] = "AMBIGUOUS FILE NAME",
    [060] = "WRONG PASSWORD",
    [061] = "USER ALREADY ENTERED",
    [062] = "NO USER ENTERED",
    [063] = "FRIEND ALREADY EXISTS",
    [064] = "NO SUCH FRIEND",
    [065] = "ATTEMPT TO CREATE TOO MANY FRIENDS",
    [066] = "ATTEMPT TO CREATE YOURSELF AS FRIEND",
    [067] = "CONTIGUOUS SPACE NOT AVAILABLE",
    [070] = "NOT DIRECTORY ACCESS",
    [071] = "SPACE NOT AVAILABLE TO EXPAND FILE",
    [072] = "SPACE ALREADY ALLOCATED",
    [073] = "NO SPACE IN DEFAULT DIRECTORIES",
    [074] = "NO SUCH FILE VERSION",
    [075] = "NO MORE PAGES AVAILABLE FOR THIS USER",
    [076] = "FILE ALREADY EXISTS",
    [077] = "ATTEMPT TO CREATE TOO MANY FILES",
    [0100] = "OUTSIDE DEVICE LIMITS",
    [0101] = "NO PREVIOUS VERSION",
    [0102] = "FILE NOT CONTIGUOUS",
    [0103] = "FILE TYPE ALREADY DEFINED",
    [0104] = "NO SUCH ACCESS CODE",
    [0105] = "FILE ALREADY OPEN",
    [0106] = "NOT WRITE ACCESS",
    [0107] = "ATTEMPT TO OPEN TOO MANY FILES",
    [0110] = "NOT WRITE AND APPEND ACCESS",
    [0111] = "NOT READ ACCESS",
    [0112] = "NOT READ, WRITE AND COMMON ACCESS",
    [0113] = "NOT READ AND WRITE ACCESS",
    [0114] = "NOT READ AND COMMON ACCESS",
    [0115] = "FILE RESERVED BY ANOTHER USER",
    [0116] = "FILE ALREADY OPENED FOR WRITE BY YOU",
    [0117] = "NO SUCH USER INDEX",
    [0120] = "NOT APPEND ACCESS",
    [0121] = "ATTEMPT TO OPEN TOO MANY MASS STORAGE FILES",
    [0122] = "ATTEMPT TO OPEN TOO MANY FILES",
    [0123] = "NOT OPEN FOR SEQUENTIAL WRITE",
    [0124] = "NOT OPEN FOR SEQUENTIAL READ",
    [0125] = "NOT OPEN FOR RANDOM WRITE",
    [0126] = "NOT OPEN FOR RANDOM READ",
    [0127] = "FILE NUMBER OUT OF RANGE",
    [0130] = "FILE NUMBER ALREADY USED",
    [0131] = "NO MORE BUFFER SPACE",
    [0132] = "NO FILE OPEN WITH THIS NUMBER",
    [0133] = "NOT MASS STORAGE FILE",
    [0134] = "FILE USED FOR WRITE",
    [0135] = "FILE USED FOR READ",
    [0136] = "FILE ONLY OPEN FOR SEQUENTIAL READ OR WRITE",
    [0137] = "NO SCRATCH FILE OPEN",
    [0140] = "FILE NOT RESERVED BY YOU",
    [0141] = "TRANSFER ERROR",
    [0142] = "FILE ALREADY RESERVED",
    [0143] = "NO SUCH BLOCK",
    [0144] = "SOURCE AND DESTINATION EQUAL",
    [0145] = "ILLEGAL ON TAPE DEVICE",
    [0146] = "END OF TAPE",
    [0147] = "DEVICE UNIT RESERVED FOR SPECIAL USE",
    [0150] = "MAIN DIRECTORY MUST BE DEFAULT",
    [0151] = "NOT LAST FILE ON TAPE",
    [0152] = "NOT TAPE DEVICE",
    [0153] = "ILLEGAL ADDRESS REFERENCE IN MONITOR CALL",
    [0154] = "SOURCE EMPTY",
    [0155] = "FILE ALREADY OPENED BY ANOTHER USER",
    [0156] = "FILE ALREADY OPENED FOR WRITE BY ANOTHER USER",
    [0157] = "MISSING PARAMETER",
    [0160] = "TWO PAGES MUST BE LEFT UNRESERVED",
    [0161] = "INVALID ERROR CODE (ND-NET)",
    [0162] = "DEVICE CANNOT BE RESERVED",
    [0163] = "OVERFLOW IN READ",
    [0164] = "DMA ERROR",
    [0165] = "BAD DATA BLOCK",
    [0166] = "CONTROL/MODUS WORD ERROR",
    [0167] = "PARITY ERROR",
    [0170] = "LRC ERROR",
    [0171] = "DEVICE ERROR (DEVICE-FUNCTION READ-LAST-STATUS TO GET STATUS)",
    [0172] = "DEVICE BUFFER OF REQUESTED SIZE NOT AVAILABLE",
    [0173] = "ILLEGAL MASS STORAGE UNIT NUMBER",
    [0174] = "ILLEGAL PARAMETER",
    [0175] = "WRITE-PROTECT VIOLATION",
    [0176] = "ERROR DETECTED BY READ AFTER WRITE",
    [0177] = "NO EOF MARK FOUND",
    [0200] = NULL,   /* "    200" ERROR CODE OUTSIDE RANGE */
    [0201] = "ILLEGAL FUNCTION CODE",
    [0202] = "TIMEOUT (NO DATA BLOCK FOUND)",
    [0203] = "PAPER FAULT",
    [0204] = "DEVICE NOT READY",
    [0205] = "DEVICE ALREADY RESERVED",
    [0206] = "NOT PERIPHERAL FILE",
    [0207] = "NO SUCH QUEUE ENTRY",
    [0210] = "NOT SO MUCH SPACE LEFT",
    [0211] = "NO SPOOLING FOR THIS DEVICE",
    [0212] = "NO SUCH QUEUE",
    [0213] = "QUEUE EMPTY",
    [0214] = "QUEUE FULL",
    [0215] = "NOT LAST USED BY YOU",
    [0216] = "INVALID ERROR CODE (ND-NET)",
    [0217] = "INVALID ERROR CODE (ND-NET)",
    [0220] = "INVALID ERROR CODE (ND-NET)",
    [0221] = "INVALID ERROR CODE (ND-NET)",
    [0222] = "INVALID ERROR CODE (ND-NET)",
    [0223] = "FORMATTING ERROR",
    [0224] = "INCOMPATIBLE DEVICE SIZES",
    [0225] = "INVALID ERROR CODE (ND-NET)",
    [0226] = "TAPE FORMAT ERROR",
    [0227] = "BLOCK COUNT ERROR",
    [0230] = "VOLUME NOT ON SPECIFIED UNIT",
    [0231] = "NOT DELETED RECORD",
    [0232] = "DEVICE ERROR",
    [0233] = "ERROR IN OBJECT ENTRY",
    [0234] = "ODD NUMBER OF BYTES (RIGHT BYTE IN LAST WORD INSIGNIFICANT)",
    [0235] = "ERROR IN BACKSPACE/FORWARD-SPACE PRINT",
    [0236] = "BLOCK FORMAT ERROR",
    [0237] = "OVERFLOW IN WRITE",
    [0240] = "ILLEGAL DEVICE TYPE",
    [0241] = "SEGMENT NOT CONTIGUOUSLY FIXED",
    [0242] = "SEGMENT NOT FIXED",
    [0243] = "APPROACHING END OF ACCOUNTING FILE",
    [0244] = "ACCOUNTING FILE FULL",
    [0245] = "NO MORE UNUSED SPOOLING FILES AVAILABLE",
    [0246] = "INCONSISTENT DIRECTORY",
    [0247] = "OBJECT ENTRY NOT USED",
    [0250] = "USER DOES NOT EXIST",
    [0251] = "DIRECTORY NOT RESERVED",
    [0252] = "NOT A MULTIPLE OF HARDWARE BLOCK SIZE",
    [0253] = "NOT INDEXED FILE",
    [0254] = "ILLEGAL FLOPPY FORMAT",
    [0255] = "FILE NOT OPEN",
    [0256] = "FILE ALREADY OPENED FOR READ OR WRITE BY YOU",
    [0257] = "USER DOES NOT EXIST IN THE SAME MAIN DIRECTORY AS YOU",
    [0260] = "FILE-ACCESS REENTRANT SEGMENTS NOT LOADED",
    [0261] = "ILLEGAL ACCESS CODE FOR REMOTE FILE",
    [0262] = "FILE-ACCESS CONNECTION ABORTED BY FILE SERVER",
    [0263] = "FILE-ACCESS CONNECTION ABORTED BY FILE SERVER ADMINISTRATOR",
    [0264] = "NO ANSWER FROM REMOTE SYSTEM; FILE-ACCESS CONNECTION ABORTED",
    [0265] = "FILE-ACCESS INITIALIZATION FAILED",
    [0266] = "UNKNOWN REMOTE SYSTEM NAME",
    [0267] = "FILE-ACCESS PROTOCOL ERROR; CONNECTION ABORTED",
    [0270] = "FILE-ACCESS INTERNAL ERROR; CALL NOT VALID IN CURRENT STATE",
    [0271] = "ILLEGAL RANGE OF LAMU IDENTIFIER",
    [0272] = "LAMU IN USE",
    [0273] = "LAMU TABLE FULL",
    [0274] = "ILLEGAL RT-PROGRAM",
    [0275] = "MAXIMUM NUMBER OF LAMUS PER RT-PROGRAM REACHED",
    [0276] = "LAMU NOT CONNECTED",
    [0277] = "NO LAMU AREA BIG ENOUGH",
    [0300] = "LAMU NOT DEFINED",
    [0301] = "ILLEGAL LOGICAL PAGE NUMBER",
    [0302] = "LOGICAL LAMU OVERLAP",
    [0303] = "CAN ONLY LOG IN ON A MAIN DIRECTORY",
    [0304] = "DIRECTORY INDEX TOO LARGE",
    [0305] = "OBJECT INDEX TOO LARGE",
    [0306] = "INVALID ERROR CODE (ND-NET)",
    [0307] = "WARNING; 2-BANK PROG. FILE, BUT SEGMENT IS ONLY 1-BANK",
    [0310] = "WARNING; NO SUCH PAGE IN DATA BANK, PROGRAM STARTS AS 1-BANK",
    [0311] = "THE SPECIFIED DEVICE IS NOT A TERMINAL",
    [0312] = "NO TERMINATION HANDLING DEFINED",
    [0313] = "NO MORE REMOTE FILE-ACCESS DATA SEGMENTS AVAILABLE",
    [0314] = "INPUT WHILE ESCAPE/LOCAL OFF IS ILLEGAL",
    [0315] = "TAD PROTOCOL ERROR, ILLEGAL OR INCONSISTENT MESSAGE",
    [0316] = "TERMINAL LINE IS NOT CONNECTED",
    [0317] = "ILLEGAL COMBINATION OF DENTE AND DTUSE BITS",
    [0320] = "DIRECTORY NOT RESERVED BY YOU",
    [0321] = "WRONG PROJECT PASSWORD",
    [0322] = "FILE-ACCESS TRANSPORT LAYER ERROR; ALL CONNECTIONS ABORTED",
    [0323] = "FILE-ACCESS INTERNAL ERROR; INVALID PARAMETER VALUE",
    [0324] = "FILE-ACCESS NOT RUNNING OR CRASHED; ALL CONNECTIONS ABORTED",
    [0325] = "WRONG FORMAT IN FILE",
    [0326] = "DIRECTORY ALREADY RESERVED FOR SPECIAL USE",
    [0327] = "UNKNOWN USER-CONTROL CODE",
    [0330] = "NO SERVICE IS AVAILABLE FOR THIS CODE",
    [0331] = "PLEASE TERMINATE CURRENT SERVICE BEFORE REQUESTING NEW SERVICE",
    [0332] = "THIS CODE IS ONLY LEGAL WITHIN A SERVICE",
    [0333] = "REMOTE FILE SERVER IS NOT AVAILABLE",
    [0334] = "ND-100 PANEL CLOCK INCORRECT",
    [0335] = "BLOCK SIZE TOO BIG FOR BUFFER PREVIOUSLY OBTAINED",
    [0336] = "ILLEGAL SEGMENT NAME",
    [0337] = "NOT OCTAL NUMBER",
    [0340] = "NOT CONTIGUOUS FILE",
    [0341] = "AMBIGUOUS COMMAND",
    [0342] = "PROTECTED COMMAND",
    [0343] = "AMBIGUOUS SUBSYSTEM",
    [0344] = "NO MORE SPOOLING PAGES LEFT",
    [0345] = "NO MORE VERSIONS CAN BE CREATED IN THIS OBJECT BLOCK",
    [0346] = "ILLEGAL BAUD RATE SPECIFIED",
    [0347] = "ILLEGAL CHARACTER LENGTH",
    [0350] = "ILLEGAL PARITY SPECIFIED",
    [0351] = "NOT LEGAL FROM RT-PROGRAM",
    [0352] = "ILLEGAL WHEN NOT ORIGINALLY OWN TERMINAL",
    [0353] = "ILLEGAL BREAK/ECHO STRATEGY",
    [0354] = "ILLEGAL SIZE OF PARAMETER ARRAY",
    [0355] = "ILLEGAL AREA SPECIFIED",
    [0356] = "NOT 8 BITS CHARACTER LENGTH",
    [0357] = "TERMINAL ALREADY IN A DISPLAY TABLE",
    [0360] = "NOT A MASTER TERMINAL",
    [0361] = "NOT CONNECTED TO SPECIFIED MASTER TERMINAL",
    [0362] = "ERROR IN DISPLAY TABLE",
    [0363] = "FATAL ERROR OCCURED DURING READ/WRITE IN SEGMENTS",
    [0364] = "BAUD RATE NOT SET BY SOFTWARE",
    [0365] = "ILLEGAL BAUD RATE IN DATA FIELD",
    [0366] = "TERMINAL IS ACTIVE",
    [0367] = "NO MORE PHYSICAL MEMORY AVAILABLE",
    [0370] = "NO MORE ALLOCATE-MEMORY-TABLE INDEXES AVAILABLE",
    [0371] = "ILLEGAL SEGMENT",
    [0372] = "ILLEGAL ADDRESS",
    [0373] = "ILLEGAL PROGRAM LAMU IDENTIFIER",
    [0374] = "PROGRAM LAMU ALREADY EXISTS",
    [0375] = "NO SUCH PROGRAM LAMU",
    [0376] = "ILLEGAL PROGRAM LAMU SIZE",
    [0377] = "PROGRAM LAMU NOT CONNECTED",
};

/* The codes above 377B SINTRAN III was measured with (metadata/sintran_error_texts_high.txt):
 * its ND-500, Octobus, microprogram and trap texts and the empty texts between them. */
static const struct {
    uint32_t code;
    const char* text;
} error_texts_high[] = {
#include "mon_error_text_high.inc"
};

/* The row of a code above 377B, or NULL when that code was not measured (binary search). */
static const char* high_text(uint32_t code) {
    size_t lo = 0, hi = sizeof error_texts_high / sizeof error_texts_high[0];
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        if (error_texts_high[mid].code == code) return error_texts_high[mid].text;
        if (error_texts_high[mid].code < code) lo = mid + 1;
        else hi = mid;
    }
    return NULL;
}

bool mon_error_text_measured(uint32_t code) {
    return code <= 0377u || high_text(code) != NULL;
}

const char* mon_error_text(uint32_t code, char* buf, size_t max) {
    if (!buf || max == 0) return NULL;
    /* 0 printed an empty text (MONPC). */
    if (code == 0u) {
        buf[0] = '\0';
        return buf;
    }
    if (code > 0377u) {
        /* A code that was not measured gives an empty text here; callers that can be handed any
         * code (64B, 65B) ask mon_error_text_measured first and stop by name. */
        const char* t = high_text(code);
        snprintf(buf, max, "%s", t ? t : "");
        return buf;
    }
    if (error_texts[code]) {
        snprintf(buf, max, "%s", error_texts[code]);
    } else {
        snprintf(buf, max, "\"%7o\" ERROR CODE OUTSIDE RANGE", (unsigned)code);
    }
    return buf;
}

bool mon_error_text_own(uint32_t code) {
    return code >= 1u && code <= 0377u && error_texts[code] != NULL;
}

void mon_print_error_text(uint32_t code) {
    char text[MON_ERROR_TEXT_MAX];
    mon_last_error_set(code);   /* RERNU, for 321B function 7 (MONTA to MONTC) */
    /* ERLIS (S3ERRP 060033B) skips the print when UEFLG bit 2 is set (060071B), the bit 321B function 3 sets from
     * the word 000004B: UE-INSTALL-C01 on lane 2 printed nothing for a 317B CREATE-FILE on a file that was there,
     * and function 7 then gave the code (BUGS.md M192). */
    if ((mon_session()->ue_flags & 04u) != 0u)
        return;
    mon_print_error_line(mon_error_text(code, text, sizeof text));
}

void mon_print_error_line(const char* text) {
    /* CR LF, the text, CR LF on the own terminal, as 64B printed it (MONPB, MONPC) and as the
     * commands print a refusal (mon_command.c) */
    mon_terminal_put_byte(1u, '\r');
    mon_terminal_put_byte(1u, '\n');
    for (const char* p = text; *p; p++) mon_terminal_put_byte(1u, (uint8_t)*p);
    mon_terminal_put_byte(1u, '\r');
    mon_terminal_put_byte(1u, '\n');
}
