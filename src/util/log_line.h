/* SPDX-License-Identifier: GPL-3.0-or-later */
/* One log line format for every module (OpenRRC, not in v2.95; the debug console is internal):
 *
 *   [   12.345] sip    info   registered 10.0.0.100
 *
 * fixed-width uptime, subsystem and level, so a log reads in columns and greps by field. ASCII only.
 * Errors, warnings and info lines always show; debug lines need debug level 1 or more, trace lines 2 or more. */
#ifndef RRC_UTIL_LOG_LINE_H
#define RRC_UTIL_LOG_LINE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum log_level { LOG_ERROR, LOG_WARN, LOG_INFO, LOG_DEBUG, LOG_TRACE };

enum log_sub {
    LOG_SYS, LOG_SIP, LOG_RTP, LOG_AUDIO, LOG_RADIO, LOG_NET, LOG_WEB, LOG_FLASH,
    LOG_COM, LOG_KEYER, LOG_USB, LOG_IO,
    LOG_SUB_COUNT
};

/* "[" 5 digits "." 3 digits "] " + 7 + 7 = 26 characters before the text. */
enum { LOG_LINE_PREFIX = 26 };

/* A module's log hook gets one tag byte: subsystem in the high nibble, level in the low one, so every call site passes a
 * single constant and the app needs one sink for all modules. */
#define LOG_TAG(sub, level) ((uint8_t)(((unsigned)(sub) << 4) | (unsigned)(level)))
#define LOG_TAG_SUB(tag) ((enum log_sub)((tag) >> 4))
#define LOG_TAG_LEVEL(tag) ((enum log_level)((tag) & 0x0fu))
/* A line that needs debug level `min` (0..3): info at 0, debug at 1, trace above. */
#define LOG_TAG_MIN(sub, min) LOG_TAG(sub, (unsigned)LOG_INFO + ((unsigned)(min) > 2u ? 2u : (unsigned)(min)))
typedef void (*log_fn)(void *ctx, uint8_t tag, const char *text);

static inline bool log_line_wanted(uint8_t debug_level, enum log_level level)
{
    return (unsigned)level <= (unsigned)LOG_INFO + debug_level;
}

/* Writes the prefix and `text` into `out` (capacity `cap`, NUL included; truncates). Returns the length written.
 * The seconds field stays five wide: it wraps after 99999 s (27.7 h). A buffer without room for the prefix gets "". */
size_t log_line_format(char *out, size_t cap, uint32_t uptime_ms, enum log_sub sub, enum log_level level,
                       const char *text);

#endif
