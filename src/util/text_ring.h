/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Lines of text handed from interrupt handlers to the main loop (OpenRRC, not in v2.95).
 *
 * An interrupt handler must not wait for a full console ring or call the network stack, so it puts its line here and returns;
 * the main loop takes the lines out and prints them. One writer at a time (interrupts do not nest on the target) and one
 * reader: the writer changes only `head` and `dropped`, the reader only `tail`, so neither side needs a lock. A line goes in
 * whole or not at all; a line that does not fit is counted in `dropped`. */
#ifndef RRC_UTIL_TEXT_RING_H
#define RRC_UTIL_TEXT_RING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { TEXT_RING_SIZE = 512 };   /* bytes, NULs included; a power of two */

struct text_ring {
    volatile char buf[TEXT_RING_SIZE];   /* volatile: the text is stored before `head` moves */
    volatile uint16_t head;              /* writer: bytes written, free-running */
    volatile uint16_t tail;              /* reader: bytes taken, free-running */
    volatile uint16_t dropped;           /* writer: lines refused, free-running */
};

void text_ring_init(struct text_ring *r);

/* Writer side. Stores `line` and its NUL, or nothing when there is no room (then counts it in `dropped`). */
bool text_ring_put(struct text_ring *r, const char *line);

/* Reader side. Copies the oldest line into `out` (cut to cap - 1 characters, always terminated when cap > 0) and removes it.
 * Returns false when the ring is empty. */
bool text_ring_get(struct text_ring *r, char *out, size_t cap);

#endif
