/*
 * MON 65B (53 decimal): ErrorMessage (QERMS)
 *
 * Displays a file system error message. Appendix A shows the messages connected to each error number. The error number is input. The program terminates.
 *
 * - The error message is displayed on the terminal. RT programs write it to the error device. The error device is normally the console.
 * - Do not input error number 0.
 *
 * Parameters:
 *   [I] ErrNumber (INTEGER): input
 *
 * Reference: ND-860228.2 EN (SINTRAN III Monitor Calls), page 171
 */

#include "mon.h"
#include "mon_file_table.h"   /* mon_end_program */
#include "mon_log.h"
#include "mon_terminal_state.h"   /* mon_last_error_program_abort */
#include "mon_calling_gen.h"
#include "ndmon/mon_error_text.h"
#include "ndmon/mon_clock.h" /* mon_clock_now, mon_date_host_to_sintran */
#include "mon_batch.h"       /* mon_error_device_get */
#include "mon_session.h"

#include <stdio.h>
#include <time.h>

/* Set while the ND-500 entry below runs the work part: the error device's report was measured for ND-100
 * programs only (P2-4), so an ND-500 program's 65B keeps its measured end without it (BUGS M173). */
static _Thread_local bool s_from_nd500;

/* The ND-500 entry the registry calls: the generated fetch (no argument is 157B), then the work
 * below. Measured on SINTRAN III VSX/500 L with nd-lang probes G65A (56B), G65B (0), G65C
 * (177777B), G65D (1), G65E (7644B) and G65F (-1), lane 2, 2026-12-02: the same as from an ND-100
 * program, except that -1 came back with 174B and printed nothing. */
MonResult mon_65B_ErrorMessage(MonContext* ctx) {
    s_from_nd500 = true;
    const MonResult r = mon_nd500_65B(ctx);
    s_from_nd500 = false;
    return r;
}

/* The report's text is not the terminal's: lane 2 printed "No such file name" in the report and "NO SUCH FILE
 * NAME" on the terminal, and for 22 codes the words differ too (366B: "Program is active" against "TERMINAL IS
 * ACTIVE"). The texts below are the file-system entries (codes 0 to 377B) of SINTRAN III's error descriptor
 * file (SYSTEM)ER-S3WD-DESC-D:EDAT, read from the floppy 250305M05-XX-03D of the norskdata-software-archive
 * (sha256 e670d4a6...47d2); ER-S3WD-DESC-D01:EDAT on 250360M04-XX-01D gives the same 241 texts. Each entry
 * there is 036B, a zero byte, a zero byte, the code, a zero byte, the entry's length (the text's + 3), the
 * text's length, the text. The floppies are SINTRAN M products; lane 2 (SINTRAN III VSX/500 L) printed
 * the table's text for every code measured: 56B, 123B, and 46B, 366B, 260B (lane B probes QERB, QERC, QERD,
 * 2026-12-20), the last two in words that differ from the terminal's. A code with no entry stops by name. */
static const char *const REPORT_TEXTS[0400] = {
    [03] = "End of file",
    [04] = "Card reader error (card read)",
    [05] = "Device not reserved",
    [022] = "No such page",
    [023] = "Not decimal number",
    [024] = "Not octal number",
    [025] = "You are not authorized to do this",
    [026] = "Directory not entered",
    [027] = "Ambiguous directory name",
    [030] = "No such device name",
    [031] = "Ambiguous device name",
    [032] = "Directory entered",
    [033] = "No such logical unit",
    [034] = "Unit occupied",
    [035] = "Master block transfer error",
    [036] = "Bit-file transfer error",
    [037] = "No more tracks available",
    [040] = "Directory not on specified unit",
    [041] = "Files open on this directory",
    [042] = "Main directory not last one released",
    [043] = "No main directory",
    [044] = "Too long parameter",
    [045] = "Ambiguous user name",
    [046] = "No such user name",
    [047] = "No such user name in main directory",
    [050] = "Attempt to create too many users",
    [051] = "User already exists",
    [052] = "User has files",
    [053] = "User is entered",
    [054] = "Not so much space unreserved in directory",
    [055] = "Reserved space already used",
    [056] = "No such file name",
    [057] = "Ambiguous file name",
    [060] = "Wrong password",
    [061] = "User already entered",
    [062] = "No user entered",
    [063] = "Friend already exists",
    [064] = "No such friend",
    [065] = "Attempt to create too many friends",
    [066] = "Attempt to create yourself as friend",
    [067] = "Contiguous space not available",
    [070] = "Not directory access",
    [071] = "Space not available to expand file",
    [072] = "Space already allocated",
    [073] = "No space in default directories",
    [074] = "No such file version",
    [075] = "No more pages available for this user",
    [076] = "File already exists",
    [077] = "Attempt to create too many files",
    [0100] = "Outside device limits",
    [0101] = "No previous version",
    [0102] = "File not contiguous",
    [0103] = "File type already defined",
    [0104] = "No such access code",
    [0105] = "File already open",
    [0106] = "Not write access",
    [0107] = "Attempt to open too many files",
    [0110] = "Not write and append access",
    [0111] = "Not read access",
    [0112] = "Not read, write and common access",
    [0113] = "Not read and write access",
    [0114] = "Not read and common access",
    [0115] = "File reserved by another user",
    [0116] = "File already opened for write by you",
    [0117] = "No such user index",
    [0120] = "Not append access",
    [0121] = "Attempt to open too many mass storage files",
    [0122] = "Attempt to open too many files",
    [0123] = "Not open for sequential write",
    [0124] = "Not open for sequential read",
    [0125] = "Not open for random write",
    [0126] = "Not open for random read",
    [0127] = "File number out of range",
    [0130] = "File number already used",
    [0131] = "No more buffer space",
    [0132] = "No file open with this number",
    [0133] = "Not mass storage file",
    [0134] = "File used for write",
    [0135] = "File used for read",
    [0136] = "File only open for sequential read or write",
    [0137] = "No scratch file open",
    [0140] = "File not reserved by you",
    [0141] = "Transfer error",
    [0142] = "File already reserved",
    [0143] = "No such block",
    [0144] = "Source and destination equal",
    [0145] = "Illegal on tape device",
    [0146] = "End of tape",
    [0147] = "Device unit reserved for special use",
    [0150] = "Main directory must be default",
    [0151] = "Not last file on tape",
    [0152] = "Not tape device",
    [0153] = "Illegal address reference in monitor call",
    [0154] = "Source empty",
    [0155] = "File already opened by another user",
    [0156] = "File already opened for write by another user",
    [0157] = "Missing parameter",
    [0160] = "Two pages must be left unreserved",
    [0161] = "No answer from remote computer",
    [0162] = "Device cannot be reserved",
    [0163] = "Overflow in read",
    [0164] = "DMA error",
    [0165] = "Bad data block",
    [0166] = "Control/modus word error",
    [0167] = "Parity error",
    [0170] = "LRC error",
    [0171] = "Device error (DEVICE-FUNCTION READ-LAST-STATUS to get status)",
    [0172] = "Device buffer of requested size not available",
    [0173] = "Illegal mass storage unit number",
    [0174] = "Illegal parameter",
    [0175] = "Write-protect violation",
    [0176] = "Error detected by read after write",
    [0177] = "No EOF mark found",
    [0200] = "Cassette not in position",
    [0201] = "Illegal function code",
    [0202] = "Timeout (no data block found)",
    [0203] = "Paper fault",
    [0204] = "Device not ready",
    [0205] = "Device already reserved",
    [0206] = "Not peripheral file",
    [0207] = "No such queue entry",
    [0210] = "Not so much space left",
    [0211] = "No spooling for this device",
    [0212] = "No such queue",
    [0213] = "Queue empty",
    [0214] = "Queue full",
    [0215] = "Not last used by you",
    [0216] = "No such channel name",
    [0217] = "No remote connection",
    [0220] = "Illegal channel",
    [0221] = "Channel already reserved on remote computer",
    [0222] = "No remote file processor",
    [0223] = "Formatting error",
    [0224] = "Incompatible device sizes",
    [0225] = "Remote processor not available",
    [0226] = "Tape format error",
    [0227] = "Block count error",
    [0230] = "Volume not on specified unit",
    [0231] = "Not deleted record",
    [0232] = "Device error",
    [0233] = "Error in object entry",
    [0234] = "Odd number of bytes (right byte in last word insignificant)",
    [0235] = "Error in backspace/forward-space print",
    [0236] = "Block format error",
    [0237] = "Overflow in write",
    [0240] = "Illegal device type",
    [0241] = "Segment not contiguously fixed",
    [0242] = "Segment not fixed",
    [0243] = "Approaching end of accounting file",
    [0244] = "Accounting file full",
    [0245] = "No more unused spooling files available",
    [0246] = "Inconsistent directory",
    [0247] = "Object entry not used",
    [0250] = "User does not exist",
    [0251] = "Directory not reserved",
    [0252] = "Not a multiple of hardware block size",
    [0253] = "Not indexed file",
    [0254] = "Illegal floppy format",
    [0255] = "File not open",
    [0256] = "File already opened for read or write by you",
    [0257] = "User does not exist in the same main directory as you",
    [0260] = "File access reentrant segments are not loaded",
    [0261] = "Illegal access code for remote file",
    [0262] = "File-access connection aborted by file server",
    [0263] = "File-access connection aborted by file server administrator",
    [0264] = "No answer from remote system; file-access connection aborted",
    [0265] = "File-access initialization failed",
    [0266] = "Unknown remote system name",
    [0267] = "File-access protocol error; connection aborted",
    [0270] = "File-access internal error; call not valid in current state",
    [0271] = "Illegal range of LAMU identifier",
    [0272] = "LAMU in use",
    [0273] = "LAMU table full",
    [0274] = "Illegal RT-program",
    [0275] = "Maximum number of LAMUs pr RT-program reached",
    [0276] = "LAMU not connected",
    [0277] = "No LAMU area big enough",
    [0300] = "LAMU not defined",
    [0301] = "Illegal logical page number",
    [0302] = "Logical LAMU overlap",
    [0303] = "You can only log in on a main directory",
    [0304] = "Directory index too large",
    [0305] = "Object index too large",
    [0306] = "Recover/dump of 2-bank programs not allowed in Nord-Net",
    [0307] = "Warning; 2-bank program file, but segment is only 1-bank",
    [0310] = "Warning; Missing page(s) in data bank, program starts as 1-bank",
    [0311] = "The specified device is not a terminal",
    [0312] = "No termination handling defined",
    [0313] = "No more remote file-access data segments available",
    [0314] = "Input while escape/local off is illegal",
    [0315] = "TAD protocol error, illegal or inconsistent message",
    [0316] = "Terminal line is not connected",
    [0317] = "Illegal combination of DENTE and DTUSE bits",
    [0320] = "Directory not reserved by you",
    [0321] = "Wrong project password",
    [0322] = "File-access transport layer error; all connections aborted",
    [0323] = "File-access internal error; invalid parameter value",
    [0324] = "File-access not running or crashed; all connections aborted",
    [0325] = "Wrong format in file",
    [0326] = "Directory already reserved for special use",
    [0327] = "Unknown user-control code",
    [0330] = "No service is available for this code",
    [0331] = "Please terminate current service before requesting new service",
    [0332] = "This code is only legal within a service",
    [0333] = "Remote file server is not available",
    [0334] = "ND-100 panel clock incorrect",
    [0335] = "Buffer size too big for buffer previously obtained",
    [0336] = "Illegal segment name",
    [0337] = "Not octal number",
    [0340] = "Not contiguous file",
    [0341] = "Ambiguous command",
    [0342] = "Protected command",
    [0343] = "Ambiguous subsystem",
    [0344] = "No more spooling pages left",
    [0345] = "No more versions can be created in this object block",
    [0346] = "Illegal baud rate specified",
    [0347] = "Illegal character length",
    [0350] = "Illegal parity specified",
    [0351] = "Not legal from RT-program",
    [0352] = "Illegal when not originally own terminal",
    [0353] = "Illegal break/echo strategy",
    [0354] = "Illegal size of parameter array",
    [0355] = "Illegal area specified",
    [0356] = "Not 8 bits character length",
    [0357] = "Terminal already in a display table",
    [0360] = "Not a master terminal",
    [0361] = "Not connected to specified master terminal",
    [0362] = "Error in display table",
    [0363] = "Fatal error occurred during read/write in segments",
    [0364] = "Baud rate not set by software",
    [0365] = "Illegal baud rate in data field",
    [0366] = "Program is active",
    [0367] = "No more physical memory available",
    [0370] = "No more allocate-mamory-table indexes available",
    [0371] = "Illegal segment",
    [0372] = "Illegal address",
    [0373] = "Illegal program LAMU identifier",
    [0374] = "Program LAMU already exists",
    [0375] = "No such program LAMU",
    [0376] = "Illegal program LAMU size",
    [0377] = "Program LAMU not connected",
};

/* The report SINTRAN III wrote on the error device after an ND-100 background program's 65B (nd-lang
 * docs/measurements/p2-3-to-p2-7-lane2-2026-12-20.md, P2-4: ACC-S-32-203900A with 56B, CPU-TYPE with 123B,
 * terminal 1, error device 1): CR LF, "ERROR   * 15B:35B * yyyy-mm-dd hh:mm:ss * BAKnn.<address>B", then
 * "SINTRAN III Runtime System", "File-system error" and the error's text, each indented 10 and ending CR LF.
 * The address is the return address of the 65B (the page checked it against both programs' call logs:
 * 066154B and 000215B); BAKnn the terminal's background program (BAK01 on terminal 1). The block goes to
 * the error device (terminal 1, the console), not to the program's own terminal: a program on terminal 39
 * had its block, named BAK02, printed by the error device (new-planc 215b-105b-other-user-2026-12-18.md,
 * OTH5, for 105B; for 65B itself new-planc tools/image/lane2-commands/Q65T.cmds, 2026-12-21: probe QERB on
 * terminal 39 printed only its own text there, and the console got the block with BAK02.10B). mon_error_report_take gives it to the host for the console. An empty text gives the
 * code in octal (10066B, nd-lang 65b-lane2-2026-12-17.md). Into report; 0, or 1 with why set when a part
 * of it was not measured (the caller stops by name before anything is printed). */
static int filesystem_report(uint32_t code, uint16_t address, char *report, size_t report_max,
                             char *why, size_t why_max)
{
    const MonSession *s = mon_session();
    uint16_t dev = 1u;
    char text[MON_ERROR_TEXT_MAX];
    struct tm t;
    if (mon_error_device_get(&dev) && dev != 1u)
    {
        snprintf(why, why_max, "ErrorMessage (65B): the report on error device %oB is not measured",
                 (unsigned)dev);
        return 1;
    }
    /* From an RT program the block names the RT program instead of BAKnn: RTP65.2B, the address after the MON
     * (nd-lang probe MRT1, RT-LOADER, docs/measurements/ue-installer-commands-lane2-2026-12-21.md section 5.19 (4)) */
    char who[MON_RT_NAME_MAX + 8];
    if (s->rt_program != NULL)
    {
        snprintf(who, sizeof who, "%s", s->rt_program->name);
    }
    else if (s->background_no == 0u)
    {
        snprintf(why, why_max,
                 "ErrorMessage (65B) from a program with no background program (batch or none): "
                 "the error "
                 "device's report is not measured");
        return 1;
    }
    else
    {
        snprintf(who, sizeof who, "BAK%02u", (unsigned)s->background_no);
    }
    (void)mon_error_text(code, text, sizeof text);
    if (text[0] == '\0')
    {
        snprintf(text, sizeof text, "%oB", (unsigned)code);
    }
    else if (code > 0377u || REPORT_TEXTS[code] == NULL)
    {
        snprintf(why, why_max,
                 "ErrorMessage (65B) for %oB: no report text for it in ER-S3WD-DESC (not measured)",
                 (unsigned)code);
        return 1;
    }
    else
    {
        snprintf(text, sizeof text, "%s", REPORT_TEXTS[code]);
    }
    if (mon_date_host_to_sintran(mon_clock_now(), &t) == NULL)
    {
        snprintf(why, why_max, "ErrorMessage (65B): no time of day for the error device's report");
        return 1;
    }
    snprintf(report, report_max,
             "\r\nERROR   * 15B:35B * %04d-%02d-%02d %02d:%02d:%02d * %s.%oB\r\n"
             "          SINTRAN III Runtime System\r\n"
             "          File-system error\r\n"
             "          %s\r\n",
             t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec, who,
             (unsigned)address, text);
    return 0;
}

/* The work part of both CPUs. The ND-100 measurements (the generated entry mon_nd100_65B: A the error number; the call does
 * not come back). Measured on SINTRAN III VSX/500 L with nd-lang probes MONQR (A 56B), MONQS
 * (A 0) and MONQT (A 177777B), lane 2: CR LF, the text, CR LF, exactly as 64B WarningMessage
 * prints it (an empty text for 0 and 177777B), and then the program ended. The carved L07 ERMSG
 * worker has the dual entry ERMSG/QERMS (see mon_64B_WarningMessage.c), so the text is printed
 * by the same routine here. After the program ended SINTRAN printed a report on the error device
 * (filesystem_report above); it is left for the host to print after its @ (mon_error_report_take). */
MonResult mon_work_65B_ErrorMessage(MonContext* ctx, MonArgs_65B* a) {
    mon_log(MON_LOG_INFO, "MON 65B: IN: ErrNumber=%oB", (unsigned int)a->ErrNumber);
    if (a->ErrNumber == 0xFFFFFFFFu) {   /* -1 from an ND-500 program (G65F) */
        mon_set_error(ctx, 0174);
        return MON_ERROR;
    }
    /* Codes above 377B: SINTRAN's own ND-500, Octobus, microprogram and trap texts, or an empty
     * text, as 64B printed them (the same ERMSG/QERMS worker; nd-lang probes MONRF, MONRG, and
     * MONRE for 127252B through 65B itself; metadata/sintran_error_texts_high.txt). 7644B from the
     * ND-500 (G65E) gave the text the table holds. A code not measured stops by name: SINTRAN's
     * lookup reads past its tables for some codes (1101B stopped MONRG with OUTSIDE SEGMENT BOUNDS). */
    if (!mon_error_text_measured(a->ErrNumber)) {
        char reason[96];
        snprintf(reason, sizeof reason, "ErrorMessage (65B) for error number %oB: not measured on SINTRAN III",
                 (unsigned)a->ErrNumber);
        mon_request_halt(ctx, reason);
        return MON_ERROR;
    }
    char report[512]; /* the head, three lines and a text of up to MON_ERROR_TEXT_MAX */
    if (!s_from_nd500)
    {
        char why[160];
        if (filesystem_report(a->ErrNumber, (uint16_t)ctx->return_address, report, sizeof report,
                              why, sizeof why) != 0)
        {
            static char reason[160];
            snprintf(reason, sizeof reason, "%s", why);
            mon_request_halt(ctx, reason);
            return MON_ERROR;
        }
    }
    mon_print_error_text(a->ErrNumber);
    if (!s_from_nd500)
        mon_error_report_set(report);
    mon_last_error_program_abort();
    mon_end_program(ctx, "ErrorMessage (65B): the program terminates");
    mon_set_success(ctx);
    return MON_SUCCESS;
}
