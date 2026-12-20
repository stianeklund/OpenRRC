/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "util/html_escape.h"

#include <stdbool.h>
#include <string.h>

#include "util/fmt.h"

/* Text escaper: " & ' < > and every byte >= 0x80 become decimal references. */
size_t html_escape(const char *text, char *out, size_t cap)
{
    size_t n = 0;
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
        bool special = *p >= 0x80 || *p == '"' || *p == '&' || *p == '\'' || *p == '<' || *p == '>';
        char piece[8];
        int len = special ? fmt_snprintf(piece, sizeof(piece), "&#%u;", (unsigned)*p)
                          : fmt_snprintf(piece, sizeof(piece), "%c", *p);
        if (len < 0 || n + (size_t)len >= cap)
            break;
        memcpy(out + n, piece, (size_t)len);
        n += (size_t)len;
    }
    if (cap > 0)
        out[n] = '\0';
    return n;
}
