/*
 * mon_error_text.h - the text SINTRAN III prints for an error code, as measured (see
 * src/support/mon_error_text.c and metadata/sintran_error_texts.txt).
 */
#ifndef MON_ERROR_TEXT_H
#define MON_ERROR_TEXT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Longest text in the tables is 98 characters (a code above 377B). */
#define MON_ERROR_TEXT_MAX 128

/* The text for code into buf, as SINTRAN III printed it; an empty text for 0 and for a code above
 * 377B that was not measured (see mon_error_text_measured). Returns buf. */
const char* mon_error_text(uint32_t code, char* buf, size_t max);

/* True when code (1 to 377B) has a text of its own; false for 0, codes above 377B and the codes
 * SINTRAN III gives ERROR CODE OUTSIDE RANGE for (1, 6, 10B, ...). */
bool mon_error_text_own(uint32_t code);

/* True when SINTRAN III's text for code was measured: 0 to 377B, and the codes above 377B in
 * metadata/sintran_error_texts_high.txt. */
bool mon_error_text_measured(uint32_t code);

/* Prints CR LF, the text, CR LF on the console, as 64B WarningMessage does. */
void mon_print_error_text(uint32_t code);

/* Prints CR LF, text, CR LF on the console. */
void mon_print_error_line(const char* text);

#endif /* MON_ERROR_TEXT_H */
