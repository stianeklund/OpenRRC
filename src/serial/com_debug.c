/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "serial/com_debug.h"
#include "util/fmt.h"

#include <string.h>

static unsigned slot(unsigned port) { return port < COM_DEBUG_PORTS ? port : COM_DEBUG_PORTS - 1u; }

void com_debug_init(struct com_debug *d, const struct com_debug_hal *hal)
{
    memset(d, 0, sizeof(*d));
    d->hal = *hal;
}

void com_debug_set_trace(struct com_debug *d, unsigned port, bool on, uint8_t program_mode)
{
    d->trace[slot(port)] = on;
    if (port == 0 && program_mode == COM_DEBUG_MODE_PORT0_BLOCKING && d->hal.set_console_blocking != NULL)
        d->hal.set_console_blocking(d->hal.ctx, !on);
}

bool com_debug_get_trace(const struct com_debug *d, unsigned port) { return d->trace[slot(port)]; }
void com_debug_set_ascii(struct com_debug *d, unsigned port, bool on) { d->ascii[slot(port)] = on; }
bool com_debug_get_ascii(const struct com_debug *d, unsigned port) { return d->ascii[slot(port)]; }
void com_debug_set_timestamp(struct com_debug *d, bool on) { d->timestamp = on; }
bool com_debug_get_timestamp(const struct com_debug *d) { return d->timestamp; }

bool com_debug_wants_trace(const struct com_debug *d, unsigned port, uint8_t debug_level)
{
    return d->trace[slot(port)] || debug_level >= COM_DEBUG_LEVEL_FORCE_TRACE;
}

size_t com_debug_format(const struct com_debug *d, unsigned port, char dir, const uint8_t *data, size_t len,
                        uint16_t stamp_ms, uint8_t program_mode, char *out, size_t cap)
{
    if (cap == 0)
        return 0;
    size_t n = 0;
    bool ok = true;
#define EMIT(...)                                                                    \
    do {                                                                             \
        if (ok) {                                                                    \
            const int w_ = fmt_snprintf(out + n, cap - n, __VA_ARGS__);                  \
            if (w_ < 0 || (size_t)w_ >= cap - n) ok = false; else n += (size_t)w_;   \
        }                                                                            \
    } while (0)

    if (d->timestamp)
        EMIT("[%05u] ", (unsigned)stamp_ms);
    EMIT("COM%u-%cX: ", port, dir);
    const bool ascii = d->ascii[slot(port)];
    const size_t count = len > COM_DEBUG_MAX_BYTES ? COM_DEBUG_MAX_BYTES : len;
    for (size_t i = 0; i < count; ++i) {
        if (ascii)
            EMIT("%c", data[i]);
        else
            EMIT("%02x ", data[i]);
        if (i >= COM_DEBUG_DUMP_LIMIT - 1 && program_mode == COM_DEBUG_MODE_SHORT_DUMP) {
            EMIT("...");
            break;
        }
    }
    EMIT("[%u]\n", (unsigned)len);
#undef EMIT
    if (!ok) {
        out[0] = '\0';
        return 0;
    }
    return n;
}

static int hex_digit(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

size_t com_debug_hex_decode(const char *text, uint8_t *out, size_t cap)
{
    size_t n = 0;
    while (n < cap) {
        const int hi = hex_digit(text[0]);
        if (hi < 0)
            break;
        const int lo = hex_digit(text[1]);
        if (lo < 0)
            break;
        out[n++] = (uint8_t)(hi * 16 + lo);
        text += 2;
    }
    return n;
}
