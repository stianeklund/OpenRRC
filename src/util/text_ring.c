/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "util/text_ring.h"

#include <string.h>

enum { MASK = TEXT_RING_SIZE - 1 };

_Static_assert((TEXT_RING_SIZE & MASK) == 0, "TEXT_RING_SIZE must be a power of two");
_Static_assert(TEXT_RING_SIZE <= 32768, "free-running 16-bit indices need the size at most half their range");

void text_ring_init(struct text_ring *r)
{
    memset((void *)r, 0, sizeof *r);
}

bool text_ring_put(struct text_ring *r, const char *line)
{
    const size_t len = strlen(line);
    const uint16_t head = r->head;
    const uint16_t used = (uint16_t)(head - r->tail);

    if (len + 1u > (size_t)(TEXT_RING_SIZE - used)) {
        r->dropped = (uint16_t)(r->dropped + 1u);
        return false;
    }
    for (size_t i = 0; i <= len; ++i)
        r->buf[(uint16_t)(head + i) & MASK] = line[i];
    r->head = (uint16_t)(head + len + 1u);   /* the reader sees the line only now */
    return true;
}

bool text_ring_get(struct text_ring *r, char *out, size_t cap)
{
    uint16_t tail = r->tail;
    size_t n = 0;
    char ch;

    if (tail == r->head)
        return false;
    while ((ch = r->buf[tail & MASK]) != '\0') {
        if (n + 1u < cap)
            out[n++] = ch;
        ++tail;
    }
    if (cap != 0)
        out[n] = '\0';
    r->tail = (uint16_t)(tail + 1u);   /* past the NUL: the writer may reuse the space now */
    return true;
}
