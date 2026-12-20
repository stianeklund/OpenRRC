/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef RRC_UTIL_HTML_ESCAPE_H
#define RRC_UTIL_HTML_ESCAPE_H
/* HTML text escaper of the firmware page builder. */
#include <stddef.h>

/* " & ' < > and bytes >= 0x80 become "&#NN;". Output is NUL terminated and truncated (on a whole reference) to `cap`.
 * Returns the length. */
size_t html_escape(const char *text, char *out, size_t cap);

#endif
