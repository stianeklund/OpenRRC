/* SPDX-License-Identifier: GPL-3.0-or-later */
/* _sbrk: grow from the heap start, refuse past the limit. Nothing in the image calls malloc; the console
 * uses _sbrk(0) for the free-memory figure. errno is not set: newlib's errno lives in its 1 KB reent block, which the image does not link. */
#include <stddef.h>
#include <stdint.h>

extern char __heap_start;
extern char __heap_limit;

static char *g_brk;

void *_sbrk(int increment)
{
    if (g_brk == NULL) {
        g_brk = &__heap_start;
    }
    char *old = g_brk;
    if (increment < 0 || increment > (int)(&__heap_limit - old)) {
        return (void *)-1;
    }
    g_brk += increment;
    return old;
}
