/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "util/fmt.h"

#include <stdbool.h>
#include <stdint.h>

struct out {
    char *buf;
    size_t cap;
    size_t len;   /* characters of the full result, also beyond cap */
};

static void put(struct out *o, char c)
{
    if (o->len + 1 < o->cap)
        o->buf[o->len] = c;
    ++o->len;
}

static void put_n(struct out *o, char c, int n)
{
    while (n-- > 0)
        put(o, c);
}

enum { F_MINUS = 1, F_PLUS = 2, F_SPACE = 4, F_ZERO = 8 };

static void put_padded(struct out *o, const char *s, int len, int width, unsigned flags)
{
    const int pad = width > len ? width - len : 0;
    if (!(flags & F_MINUS))
        put_n(o, ' ', pad);
    for (int i = 0; i < len; ++i)
        put(o, s[i]);
    if (flags & F_MINUS)
        put_n(o, ' ', pad);
}

/* One integer conversion. `neg` with the magnitude in `v`. */
static void put_integer(struct out *o, unsigned long v, bool neg, unsigned base, bool upper, char sign_flag_char,
                        int width, int precision, unsigned flags, const char *prefix)
{
    char digits[24];
    int n = 0;
    const char *set = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    if (!(precision == 0 && v == 0)) {
        do {
            digits[n++] = set[v % base];
            v /= base;
        } while (v != 0);
    }
    const int zeros = precision > n ? precision - n : 0;
    char sign = neg ? '-' : sign_flag_char;
    int prefix_len = 0;
    while (prefix != NULL && prefix[prefix_len] != '\0')
        ++prefix_len;
    const int body = (sign != 0 ? 1 : 0) + prefix_len + zeros + n;
    int pad = width > body ? width - body : 0;
    const bool zero_pad = (flags & F_ZERO) && !(flags & F_MINUS) && precision < 0;
    if (!(flags & F_MINUS) && !zero_pad)
        put_n(o, ' ', pad);
    if (sign != 0)
        put(o, sign);
    for (int i = 0; i < prefix_len; ++i)
        put(o, prefix[i]);
    if (zero_pad)
        put_n(o, '0', pad);
    put_n(o, '0', zeros);
    while (n != 0)
        put(o, digits[--n]);
    if (flags & F_MINUS)
        put_n(o, ' ', pad);
}

int fmt_vsnprintf(char *out, size_t cap, const char *fmt, va_list ap)
{
    struct out o = { out, out != NULL ? cap : 0, 0 };
    const char *p = fmt;

    while (*p != '\0') {
        if (*p != '%') {
            put(&o, *p++);
            continue;
        }
        const char *start = p++;
        unsigned flags = 0;
        for (;; ++p) {
            if (*p == '-') flags |= F_MINUS;
            else if (*p == '+') flags |= F_PLUS;
            else if (*p == ' ') flags |= F_SPACE;
            else if (*p == '0') flags |= F_ZERO;
            else break;
        }
        int width = 0;
        if (*p == '*') {
            width = va_arg(ap, int);
            if (width < 0) {
                flags |= F_MINUS;
                width = -width;
            }
            ++p;
        } else {
            while (*p >= '0' && *p <= '9')
                width = width * 10 + (*p++ - '0');
        }
        int precision = -1;
        if (*p == '.') {
            ++p;
            precision = 0;
            if (*p == '*') {
                precision = va_arg(ap, int);
                if (precision < 0)
                    precision = -1;
                ++p;
            } else {
                while (*p >= '0' && *p <= '9')
                    precision = precision * 10 + (*p++ - '0');
            }
        }
        int length = 0;   /* 0 int, 1 long, 2 size_t, -1 short, -2 char */
        if (*p == 'l') {
            length = 1;
            ++p;
        } else if (*p == 'z') {
            length = 2;
            ++p;
        } else if (*p == 'h') {
            length = -1;
            ++p;
            if (*p == 'h') {
                length = -2;
                ++p;
            }
        }
        const char sign_flag = (flags & F_PLUS) ? '+' : (flags & F_SPACE) ? ' ' : 0;
        const char conv = *p;
        if (conv == '\0')
            break;
        ++p;
        switch (conv) {
        case 'd':
        case 'i': {
            long v;
            if (length == 1) v = va_arg(ap, long);
            else if (length == 2) v = (long)va_arg(ap, size_t);
            else v = va_arg(ap, int);
            if (length == -1) v = (short)v;
            else if (length == -2) v = (signed char)v;
            const bool neg = v < 0;
            const unsigned long mag = neg ? 0ul - (unsigned long)v : (unsigned long)v;
            put_integer(&o, mag, neg, 10, false, sign_flag, width, precision, flags, NULL);
            break;
        }
        case 'u':
        case 'o':
        case 'x':
        case 'X': {
            unsigned long v;
            if (length == 1) v = va_arg(ap, unsigned long);
            else if (length == 2) v = va_arg(ap, size_t);
            else v = va_arg(ap, unsigned int);
            if (length == -1) v = (unsigned short)v;
            else if (length == -2) v = (unsigned char)v;
            const unsigned base = conv == 'u' ? 10u : conv == 'o' ? 8u : 16u;
            put_integer(&o, v, false, base, conv == 'X', 0, width, precision, flags, NULL);
            break;
        }
        case 'p': {
            const unsigned long v = (unsigned long)(uintptr_t)va_arg(ap, void *);
            put_integer(&o, v, false, 16, false, 0, width, precision, flags, "0x");
            break;
        }
        case 'c': {
            const char c = (char)va_arg(ap, int);
            put_padded(&o, &c, 1, width, flags);
            break;
        }
        case 's': {
            const char *s = va_arg(ap, const char *);
            if (s == NULL)
                s = "(null)";
            int len = 0;
            while (s[len] != '\0' && (precision < 0 || len < precision))
                ++len;
            put_padded(&o, s, len, width, flags);
            break;
        }
        case '%':
            put(&o, '%');
            break;
        default:   /* unsupported: copy the whole specification */
            while (start < p)
                put(&o, *start++);
            break;
        }
    }
    if (o.cap != 0)
        o.buf[o.len < o.cap ? o.len : o.cap - 1] = '\0';
    return (int)o.len;
}

int fmt_snprintf(char *out, size_t cap, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    const int n = fmt_vsnprintf(out, cap, fmt, ap);
    va_end(ap);
    return n;
}
