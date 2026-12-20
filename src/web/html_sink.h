/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Bounded text builder for the generated web pages: every append is checked and overflow is sticky. */
#ifndef RRC_NET_HTML_SINK_H
#define RRC_NET_HTML_SINK_H

#include <stdbool.h>
#include <stddef.h>

struct html_sink {
    char *out;
    size_t cap;
    size_t len;        /* bytes stored in `out` */
    size_t total;      /* bytes appended since init, stored or not (== len unless windowed) */
    size_t skip;       /* windowed: bytes of the answer dropped in front of `out` */
    bool windowed;
    bool overflow;
};

/* `out` is NUL terminated from the start (cap must be at least 1). */
void html_sink_init(struct html_sink *s, char *out, size_t cap);
/* Window onto a longer answer: the first `skip` bytes are dropped, the next `cap` bytes are stored (no NUL terminator), the
 * rest is only counted in `total`. Running a generator through a window of the same answer repeatedly lets a long page be
 * sent in pieces without a buffer for the whole page. Only a single append that is too large to format (html_sink_printf)
 * sets `overflow`. `cap` may be 0 (just measure). */
void html_sink_init_window(struct html_sink *s, char *out, size_t cap, size_t skip);
void html_sink_put(struct html_sink *s, const char *text);
/* Appends raw bytes (the text builders above stop at a NUL). The buffer stays NUL terminated. */
void html_sink_put_bytes(struct html_sink *s, const void *data, size_t len);
/* Appends `text` escaped (" & ' < > and bytes >= 0x80 as &#NN;). */
void html_sink_put_escaped(struct html_sink *s, const char *text);
/* printf-style append (conversions of <stdio.h> snprintf). */
void html_sink_printf(struct html_sink *s, const char *format, ...);
/* "<tr><td>label</td><td>value</td></tr>\n" with both texts escaped
 * (" & ' < > and bytes >= 0x80 become &#NN;). */
void html_sink_row(struct html_sink *s, const char *label, const char *value);
void html_sink_row_mono(struct html_sink *s, const char *label, const char *value);
/* Length of the whole answer on success (`total`), 0 on overflow. */
size_t html_sink_finish(const struct html_sink *s);

#endif
