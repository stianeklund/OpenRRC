/* SPDX-License-Identifier: GPL-3.0-or-later */
/* COMx hex/ASCII trace of the RRC-1258 debug menu: switches, trace formatter and hex decoder.
 *
 * Four ports (COM0..COM3) each have a trace switch and an ASCII switch; one more switch adds a
 * 16-bit millisecond stamp to every trace line. The formatter writes into a caller buffer, the
 * caller sends it to the console. No globals, no console access here. */
#ifndef RRC_SERIAL_COM_DEBUG_H
#define RRC_SERIAL_COM_DEBUG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    COM_DEBUG_PORTS = 4,
    COM_DEBUG_DUMP_LIMIT = 25,      /* bytes shown in program mode 2 before the ellipsis */
    COM_DEBUG_MODE_SHORT_DUMP = 2,  /* program mode that shortens the dump */
    COM_DEBUG_MODE_PORT0_BLOCKING = 15, /* program mode that couples COM0 trace to the console-blocking flag */
    COM_DEBUG_MAX_BYTES = 255,      /* the length counter is 8 bit; longer frames are clamped */
    COM_DEBUG_LEVEL_FORCE_TRACE = 3 /* global debug level that traces every port */
};

struct com_debug_hal {
    void *ctx;
    /* In program mode 15 a COM0 trace switch also sets the console blocking flag
     * (inverted: tracing on means blocking off). May be NULL. */
    void (*set_console_blocking)(void *ctx, bool blocking);
};

struct com_debug {
    struct com_debug_hal hal;
    bool trace[COM_DEBUG_PORTS];
    bool ascii[COM_DEBUG_PORTS];
    bool timestamp;
};

void com_debug_init(struct com_debug *d, const struct com_debug_hal *hal);

/* Port numbers above 3 behave as COM3. Values other than
 * 0/1 are stored as given (the console sends 0 or 1). */
void com_debug_set_trace(struct com_debug *d, unsigned port, bool on, uint8_t program_mode);
bool com_debug_get_trace(const struct com_debug *d, unsigned port);
void com_debug_set_ascii(struct com_debug *d, unsigned port, bool on);
bool com_debug_get_ascii(const struct com_debug *d, unsigned port);
void com_debug_set_timestamp(struct com_debug *d, bool on);
bool com_debug_get_timestamp(const struct com_debug *d);

/* True when a frame on `port` is traced: its switch, or debug level >= 3. */
bool com_debug_wants_trace(const struct com_debug *d, unsigned port, uint8_t debug_level);

/* One trace line: optional "[%05u] " stamp, "COM<port>-<dir>X: ", the bytes as "%02x " or
 * as characters, then "[len]\n". `dir` is 'T' or 'R'. In program mode 2 the dump stops after 25 bytes
 * with "...". Returns the length written, or 0 when `cap` is too small (nothing is half-written). */
size_t com_debug_format(const struct com_debug *d, unsigned port, char dir, const uint8_t *data, size_t len,
                        uint16_t stamp_ms, uint8_t program_mode, char *out, size_t cap);

/* Decodes pairs of hex digits (either case) until the first character that is not part of a full
 * pair; returns the byte count. Deviation: v2.95 accepts a non-hex second digit of
 * a pair and stores garbage; here the pair is not decoded. */
size_t com_debug_hex_decode(const char *text, uint8_t *out, size_t cap);

#endif
