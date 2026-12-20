/* SPDX-License-Identifier: GPL-3.0-or-later */
/* printf engine of the RRC-1258 console and of every string the firmware builds.
 *
 * The differences from the C library printf matter on the wire,
 * because the SIP and HTTP messages are built with this function:
 *   - every LF is written as CR LF (also when formatting into a buffer);
 *   - a conversion is  %[0| ][digit][l|L]conv  with a single width digit and no precision;
 *   - conv d i D I (signed), u U, x X (always lowercase hex), c C, s S; any other character,
 *     including '%', is copied as it is and consumes no argument;
 *   - a width without a leading 0 or space flag ("%5d") is not a width: the digit is the
 *     conversion and is copied;
 *   - for a negative number the '-' comes before the padding.
 * All numeric arguments are read as 32-bit values. */
#ifndef RRC_APP_CONSOLE_FMT_H
#define RRC_APP_CONSOLE_FMT_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

typedef void (*console_putc_fn)(void *ctx, uint8_t c);

/* The console's printf: format into `putc`, one character at a time. Returns the number of characters sent. */
size_t console_vprint(console_putc_fn putc, void *ctx, const char *fmt, va_list ap);
size_t console_print(console_putc_fn putc, void *ctx, const char *fmt, ...);

/* sprintf: format into `out` (capacity `cap` including the NUL; truncates). Returns the
 * length the full result has, without the NUL. v2.95 returns a pointer to the end of an
 * unbounded buffer instead. */
size_t console_vformat(char *out, size_t cap, const char *fmt, va_list ap);
size_t console_format(char *out, size_t cap, const char *fmt, ...);

#endif
