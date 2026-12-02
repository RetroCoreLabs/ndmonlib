/*
 * MON 113B [CLOCK/GetCurrentTime]
 *
 * Gets the current system time and date.
 *
 * - The current system time is returned as basic time units, seconds, minutes,
 *   hours, day, month, and year.
 * - Basic time units = 50 per second (20ms each).
 *
 * Parameters:
 *   [O] TimeBuffer (ARRAY of 7 INTEGERs):
 *       [0] Basic time units (1/50 s) within the current second, 0 to 49
 *       [1] Seconds (0-59)
 *       [2] Minutes (0-59)
 *       [3] Hours (0-23)
 *       [4] Day (1-31)
 *       [5] Month (1-12)
 *       [6] Year, the full year (1988), measured: see the note at the write below
 *
 * Reference: SINTRAN III Monitor Calls (ND-860228.2 EN). It lists the seventh
 * word only as "%Year." and never states a width, so the manual settles
 * nothing here either way.
 */

#include "mon.h"
#include "mon_log.h"
#include "mon_errors.h"
#include "mon_clock.h"

#include "mon_calling_gen.h"

/* The ND-500 entry the registry calls: the generated one (calling.nd500 of
 * 113B_GetCurrentTime.yaml: CALLG GetCurrentTime, 1, TimeBuffer; seven 32-bit words). The
 * ND-100 entry is mon_nd100_113B: A the address of a list whose one entry is the address of the
 * seven 16-bit words; back at P+1 with A, D, T and X as they were - SINTRAN III VSX/500 L on
 * nd100x, nd-lang probe MONPA case 07. Both run the work part below. */
MonResult mon_113B_GetCurrentTime(MonContext* ctx) {
    return mon_nd500_113B(ctx);
}

/* The work part, the same for both CPUs. */
MonResult mon_work_113B_GetCurrentTime(MonContext* ctx, MonArgs_113B* a) {
    /* Current time via the MON clock (pinned UTC instant in deterministic mode, else real host
     * localtime), with the units passed within that second from the same reading. */
    uint32_t units = 0;
    time_t now = mon_clock_now_units(&units);
    struct tm tm_storage;
    struct tm* tm_now = mon_date_host_to_sintran(now, &tm_storage);

    if (!tm_now) {
        mon_log(MON_LOG_WARN, MON_ID_113B ": Failed to get local time");
        mon_set_error(ctx, MON_ERR_ILLEGAL_PARAMETER);  /* 174B Illegal parameter */
        return MON_ERROR;
    }

    /* [0] Basic time units within the current second, 0 to 49: SINTRAN III gave 46B with the
     * seconds (26B) in the next word (nd-lang probe MONPA case 07). It was the units since
     * midnight, which does not fit the 16-bit word of the ND-100 and is not what SINTRAN gives. */
    a->TimeBuffer[0] = units;
    a->TimeBuffer[1] = (uint32_t)tm_now->tm_sec;          /* [1] Seconds (0-59) */
    a->TimeBuffer[2] = (uint32_t)tm_now->tm_min;          /* [2] Minutes (0-59) */
    a->TimeBuffer[3] = (uint32_t)tm_now->tm_hour;         /* [3] Hours (0-23) */
    a->TimeBuffer[4] = (uint32_t)tm_now->tm_mday;         /* [4] Day (1-31) */
    a->TimeBuffer[5] = (uint32_t)(tm_now->tm_mon + 1);    /* [5] Month (1-12) - tm_mon is 0-11 */

    /* [6] Year, the full year.
     *
     * MEASURED 2026-11-30: SINTRAN III VSX/500 L on nd100x (lane 2) gave 003704B = 1988 to an
     * ND-100 program (nd-lang probe MONPA case 07; the pack's clock reads 16 DECEMBER 1988).
     * That settles the question below. The note is kept as it was written before the
     * measurement. This returned tm_year % 100 until 2026-08-08.
     *
     * What is settled:
     *   - This buffer is seven separate words, not the packed 32-bit ND date
     *     word used for file-system dates (that one crams year/month/day/
     *     hour/minute/second into one word, year as a 6-bit offset from 1950).
     *     The MON 113B manual page lists the seven words individually, and
     *     MP-P2-N500.NPL from line 1310 copies all seven resident clock words
     *     verbatim to the ND-500, widening each to 32 bits and converting
     *     nothing. So the packed format does not apply here.
     *
     * What is NOT settled - the width of this word:
     *   - The manual never states it. The MON 113B page gives the seventh word
     *     only as "%Year.", and MON 111B SetClock likewise says only "Year.".
     *   - The one piece of evidence either way is a single line of SINTRAN.
     *     RP-P2-ACCRT.NPL packs an accounting record right after the call:
     *         "TPARA+ACBASE"; *MON 2CLOC     % GET TIME OF DUMP    (line 184)
     *         D:=0; A:=YEAR-3554/\77; ...                          (line 186)
     *     TPARA is this same seven-word buffer (declared above it as BUNI,
     *     SEC, MINUT, HOUR, DAY, MNTH, YEAR). The radix there is octal - the
     *     mask 77 is 63, six contiguous bits, whereas 77 decimal would be the
     *     nonsense mask 1001101 - so 3554 is 1900. Subtracting 1900 from the
     *     returned value only makes sense if it is a full year: on 85 it goes
     *     negative. That is the whole argument.
     *   - Against it: that line uses a base of 1900, while the file-date
     *     format uses 1950, so the two are not one consistent convention.
     *   - Do not cite the MON YAML corpus. Its "last two digits (tm_year %
     *     100)" note quotes this C file, so it was written from the emulator.
     *
     * No observation distinguishes the two. For any 1980s date, a caller that
     * prefixes "19" to the low two digits prints the same thing whichever it
     * received. The ND LINKER does exactly that, which is why its banner still
     * reads 1926 with this fix in place.
     *
     * What would settle it: a capture from a real SINTRAN III system showing a
     * date rendered from this call, or the resident clock's own year cell read
     * out of a live system or a memory image.
     */
    a->TimeBuffer[6] = (uint32_t)(tm_now->tm_year + 1900);

    mon_log(MON_LOG_DEBUG, MON_ID_113B ": OUT: Time=%02d:%02d:%02d Date=%02d/%02d/%04d Units=%u",
            tm_now->tm_hour, tm_now->tm_min, tm_now->tm_sec,
            tm_now->tm_mday, tm_now->tm_mon + 1, (tm_now->tm_year + 1900), units);

    mon_set_success(ctx);
    return MON_SUCCESS;
}
