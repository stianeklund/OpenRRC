/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Small snprintf with C semantics for the subset this firmware uses, replacing newlib's (which needs about 600 bytes of
 * stack per call and pulls in floating point, malloc and ~25 KB of flash). Text is identical to the C library's for:
 *   flags - + space 0, width (digits or *), precision (digits or *; minimum digits for integers, maximum characters for
 *   %s), length h hh l z, conversions d i u o x X c s p %.
 * Not supported (printed as written, argument not consumed): floating point, ll/j/t, %n.
 * Line feeds are written as they are; console_fmt.h is the engine that writes CR LF. */
#ifndef RRC_UTIL_FMT_H
#define RRC_UTIL_FMT_H

#include <stdarg.h>
#include <stddef.h>

/* Like C99 vsnprintf: writes at most cap - 1 characters and a NUL (when cap > 0); returns the length of the full result. */
int fmt_vsnprintf(char *out, size_t cap, const char *fmt, va_list ap) __attribute__((format(printf, 3, 0)));
int fmt_snprintf(char *out, size_t cap, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

#endif
