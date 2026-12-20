/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "web/html_sink.h"

#include <stdarg.h>
#include <string.h>

#include "util/fmt.h"

enum { WINDOW_FORMAT_MAX = 512 };   /* largest single html_sink_printf of a windowed sink */

void html_sink_init(struct html_sink *s, char *out, size_t cap)
{
    s->out = out;
    s->cap = cap;
    s->len = 0;
    s->total = 0;
    s->skip = 0;
    s->windowed = false;
    s->overflow = cap == 0;
    if (cap > 0) {
        out[0] = '\0';
    }
}

void html_sink_init_window(struct html_sink *s, char *out, size_t cap, size_t skip)
{
    s->out = out;
    s->cap = cap;
    s->len = 0;
    s->total = 0;
    s->skip = skip;
    s->windowed = true;
    s->overflow = false;
}

/* Every append ends here. A bounded sink keeps the whole text and a NUL; a windowed one keeps the part inside its window. */
static void append(struct html_sink *s, const void *data, size_t n)
{
    if (s->windowed) {
        const size_t begin = s->total;
        s->total += n;
        if (begin + n <= s->skip || begin >= s->skip + s->cap) {
            return;
        }
        const size_t from = begin < s->skip ? s->skip - begin : 0;
        size_t take = n - from;
        if (take > s->cap - s->len) {
            take = s->cap - s->len;
        }
        memcpy(s->out + s->len, (const char *)data + from, take);
        s->len += take;
        return;
    }
    if (s->overflow || n >= s->cap - s->len) {
        s->overflow = true;
        return;
    }
    memcpy(s->out + s->len, data, n);
    s->len += n;
    s->total = s->len;
    s->out[s->len] = '\0';
}

void html_sink_put(struct html_sink *s, const char *text)
{
    append(s, text, strlen(text));
}

void html_sink_put_bytes(struct html_sink *s, const void *data, size_t len)
{
    append(s, data, len);
}

void html_sink_put_escaped(struct html_sink *s, const char *text)
{
    for (const unsigned char *p = (const unsigned char *)text; *p != '\0'; ++p) {
        bool special = *p >= 0x80 || *p == '"' || *p == '&' || *p == '\'' || *p == '<' || *p == '>';
        if (special) {
            html_sink_printf(s, "&#%u;", (unsigned)*p);
        } else {
            html_sink_put_bytes(s, p, 1);
        }
    }
}

void html_sink_printf(struct html_sink *s, const char *format, ...)
{
    va_list ap;

    if (s->overflow) {
        return;
    }
    va_start(ap, format);
    if (s->windowed) {
        char piece[WINDOW_FORMAT_MAX];
        const int n = fmt_vsnprintf(piece, sizeof piece, format, ap);
        if (n < 0 || (size_t)n >= sizeof piece) {
            s->overflow = true;
        } else {
            append(s, piece, (size_t)n);
        }
    } else {
        const int n = fmt_vsnprintf(s->out + s->len, s->cap - s->len, format, ap);
        if (n < 0 || (size_t)n >= s->cap - s->len) {
            s->overflow = true;
            s->out[s->len] = '\0';
        } else {
            s->len += (size_t)n;
            s->total = s->len;
        }
    }
    va_end(ap);
}

/* Row helper with its escaper: both texts are escaped straight into the sink, so there is no buffer and no limit
 * (every caller's texts stay far below 511 escaped bytes, so the output is the same as with a 512 byte buffer). */
/* Overview row whose value is a technical identifier (address, hash, register): class "m" sets it in monospace. */
void html_sink_row_mono(struct html_sink *s, const char *label, const char *value)
{
    html_sink_put(s, "<tr><td>");
    html_sink_put_escaped(s, label);
    html_sink_put(s, "</td><td class=\"m\">");
    html_sink_put_escaped(s, value);
    html_sink_put(s, "</td></tr>\n");
}

void html_sink_row(struct html_sink *s, const char *label, const char *value)
{
    html_sink_put(s, "<tr><td>");
    html_sink_put_escaped(s, label);
    html_sink_put(s, "</td><td>");
    html_sink_put_escaped(s, value);
    html_sink_put(s, "</td></tr>\n");
}

size_t html_sink_finish(const struct html_sink *s)
{
    return s->overflow ? 0 : s->total;
}
