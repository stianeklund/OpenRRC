/* SPDX-License-Identifier: GPL-3.0-or-later */
/* printf engine of the console. */
#include "app/console_fmt.h"

#include <stdbool.h>

struct emitter {
    console_putc_fn putc;       /* NULL: write into buf */
    void *ctx;
    char *buf;
    size_t cap;
    size_t count;               /* characters produced, also beyond the buffer */
};

static void emit_raw(struct emitter *e, uint8_t c)
{
    if (e->putc != NULL)
        e->putc(e->ctx, c);
    else if (e->buf != NULL && e->cap != 0 && e->count + 1 < e->cap)
        e->buf[e->count] = (char)c;
    ++e->count;
}

/* LF becomes CR LF for serial terminals */
static void emit(struct emitter *e, uint8_t c)
{
    if (c == '\n')
        emit_raw(e, '\r');
    emit_raw(e, c);
}

static bool is_flag(char c)
{
    return c == '0' || c == ' ';
}

static void emit_number(struct emitter *e, uint32_t value, unsigned base, unsigned width, char pad)
{
    char digits[12];
    unsigned n = 0;
    do {
        unsigned d = value % base;
        digits[n++] = (char)(d < 10 ? '0' + d : 'a' + (d - 10));
        value /= base;
    } while (value != 0);
    for (unsigned i = n; i < width; ++i)
        emit(e, (uint8_t)pad);
    while (n != 0)
        emit(e, (uint8_t)digits[--n]);
}

static void run(struct emitter *e, const char *fmt, va_list ap)
{
    const char *p = fmt;
    while (*p != '\0') {
        if (*p != '%') {
            emit(e, (uint8_t)*p++);
            continue;
        }
        char conv;
        unsigned width = 0;
        char pad = 0;
        if (!is_flag(p[1])) {
            conv = p[1];
            p += 2;
        } else {
            pad = p[1];
            conv = p[2];
            if ((unsigned)(uint8_t)(conv - '0') >= 10u) {
                p += 3;                  /* flag without a width digit */
            } else {
                width = (unsigned)(conv - '0');
                conv = p[3];
                p += 4;
            }
        }
        if (conv == '\0')
            return;                      /* stop at the NUL */
        if (conv == 'l' || conv == 'L') {
            conv = *p;
            if (conv == '\0')
                return;
            ++p;
        }
        switch (conv) {
        case 'd': case 'i': case 'D': case 'I': {
            int32_t v = (int32_t)va_arg(ap, unsigned int);
            uint32_t mag = (uint32_t)v;
            if (v < 0) {
                mag = 0u - mag;
                emit(e, '-');
            }
            emit_number(e, mag, 10, width, pad);
            break;
        }
        case 'u': case 'U':
            emit_number(e, va_arg(ap, unsigned int), 10, width, pad);
            break;
        case 'x': case 'X':
            emit_number(e, va_arg(ap, unsigned int), 16, width, pad);
            break;
        case 's': case 'S': {
            const char *s = va_arg(ap, const char *);
            if (s == NULL)
                s = "(null)";
            while (*s != '\0')
                emit(e, (uint8_t)*s++);
            break;
        }
        case 'c': case 'C':
            emit(e, (uint8_t)va_arg(ap, unsigned int));
            break;
        default:
            emit(e, (uint8_t)conv);
            break;
        }
    }
}

size_t console_vprint(console_putc_fn putc, void *ctx, const char *fmt, va_list ap)
{
    struct emitter e = {putc, ctx, NULL, 0, 0};
    run(&e, fmt, ap);
    return e.count;
}

size_t console_print(console_putc_fn putc, void *ctx, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    size_t n = console_vprint(putc, ctx, fmt, ap);
    va_end(ap);
    return n;
}

size_t console_vformat(char *out, size_t cap, const char *fmt, va_list ap)
{
    struct emitter e = {NULL, NULL, out, cap, 0};
    run(&e, fmt, ap);
    if (cap != 0)
        out[e.count < cap ? e.count : cap - 1] = '\0';
    return e.count;
}

size_t console_format(char *out, size_t cap, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    size_t n = console_vformat(out, cap, fmt, ap);
    va_end(ap);
    return n;
}
