/*
 * mon_printf.h - MON_PRINTF_FUNC, the format check for a printf-style function of ndmonlib, the
 * same on every host and compiler.
 *
 * MON_PRINTF_FUNC(f, a): argument f of the function is a printf format and the values start at
 * argument a, so the compiler checks every call. The function hands the format to the C library
 * (vsnprintf).
 *
 * On MinGW GCC the plain "printf" check is the one for Microsoft's msvcrt printf, which has no
 * %zu: every %zu was a warning in the sintranx Windows CI build (mon_call_log.c, mon_dump.c).
 * MinGW's own headers name the check that matches the C library in use: __MINGW_PRINTF_FORMAT
 * is gnu_printf when __USE_MINGW_ANSI_STDIO is 1 (as sintranx and nd100x build it) and ms_printf
 * when not. nd100x does the same in src/ndlib/nd_printf.h.
 */
#ifndef MON_PRINTF_H
#define MON_PRINTF_H

#include <stdio.h> /* on MinGW it brings _mingw.h, which defines __MINGW_PRINTF_FORMAT */

#if defined(__GNUC__) && defined(__MINGW_PRINTF_FORMAT)
#define MON_PRINTF_FUNC(f, a) __attribute__((format(__MINGW_PRINTF_FORMAT, f, a)))
#elif defined(__GNUC__) || defined(__clang__)
#define MON_PRINTF_FUNC(f, a) __attribute__((format(printf, f, a)))
#else
#define MON_PRINTF_FUNC(f, a)
#endif

#endif /* MON_PRINTF_H */
