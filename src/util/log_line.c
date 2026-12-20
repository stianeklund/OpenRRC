/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "util/log_line.h"

#include <string.h>

/* Fixed 6-character fields, padded with spaces: no pointer table, no printf. */
static const char SUBS[LOG_SUB_COUNT][6] = {"sys   ", "sip   ", "rtp   ", "audio ", "radio ", "net   ",
                                            "web   ", "flash ", "com   ", "keyer ", "usb   ", "io    "};
static const char LEVELS[][6] = {"error ", "warn  ", "info  ", "debug ", "trace "};

size_t log_line_format(char *out, size_t cap, uint32_t uptime_ms, enum log_sub sub, enum log_level level,
                       const char *text)
{
    if (cap <= LOG_LINE_PREFIX) {
        if (cap != 0)
            out[0] = '\0';
        return 0;
    }
    /* "[sssss.mmm] ": digits right to left, seconds padded with spaces. */
    uint32_t v = uptime_ms % (100000u * 1000u);
    for (unsigned i = 9; i >= 1; --i) {
        if (i == 6) {
            out[i] = '.';
        } else if (i > 6 || v != 0 || i == 5) {
            out[i] = (char)('0' + v % 10u);
            v /= 10u;
        } else {
            out[i] = ' ';
        }
    }
    out[0] = '[';
    out[10] = ']';
    out[11] = ' ';
    memcpy(out + 12, SUBS[(unsigned)sub < LOG_SUB_COUNT ? sub : LOG_SYS], 6);
    out[18] = ' ';
    memcpy(out + 19, LEVELS[(unsigned)level <= LOG_TRACE ? level : LOG_TRACE], 6);
    out[25] = ' ';

    size_t n = LOG_LINE_PREFIX;
    if (text != NULL) {
        /* Module texts may carry the line breaks of the old free-form log: the line has its own, the sink ends it. */
        size_t len = strlen(text);
        while (len != 0 && (text[len - 1] == '\n' || text[len - 1] == '\r'))
            --len;
        while (len != 0 && (*text == '\n' || *text == '\r')) {
            ++text;
            --len;
        }
        if (len > cap - 1 - n)
            len = cap - 1 - n;
        memcpy(out + n, text, len);
        n += len;
    }
    out[n] = '\0';
    return n;
}
