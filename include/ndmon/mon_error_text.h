/*
 * mon_error_text.h - the text SINTRAN III prints for an error code, as measured (see
 * src/support/mon_error_text.c and metadata/sintran_error_texts.txt).
 */
#ifndef MON_ERROR_TEXT_H
#define MON_ERROR_TEXT_H

#include <stddef.h>
#include <stdint.h>

/* Longest text in the table is 66 characters. */
#define MON_ERROR_TEXT_MAX 80

/* The text for code into buf; an empty text for 0 and codes above 377B. Returns buf. */
const char* mon_error_text(uint32_t code, char* buf, size_t max);

/* Prints CR LF, the text, CR LF on the console, as 64B WarningMessage does. */
void mon_print_error_text(uint32_t code);

#endif /* MON_ERROR_TEXT_H */
