/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "util/ipv4.h"

#include <string.h>

static bool is_digit(char ch)
{
    return ch >= '0' && ch <= '9';
}

bool ipv4_parse_loose(const char *text, uint8_t out[4])
{
    for (unsigned i = 0; i < 4; ++i) {
        if (!is_digit(*text))
            return false;
        unsigned value = 0;
        while (is_digit(*text)) {
            /* Saturate above 255 so a long digit string cannot wrap around to a valid value. */
            if (value <= 255u)
                value = value * 10u + (unsigned)(*text - '0');
            ++text;
        }
        if (value > 255u)
            return false;
        out[i] = (uint8_t)value;
        while (*text != '\0' && !is_digit(*text))
            ++text;
    }
    return true;
}

bool ipv4_parse(const char *text, uint8_t ip[4])
{
    uint8_t out[4];

    for (unsigned i = 0; i < 4; ++i) {
        if (!is_digit(*text))
            return false;
        unsigned value = 0;
        unsigned digits = 0;
        while (is_digit(*text)) {
            value = value * 10u + (unsigned)(*text - '0');
            if (++digits > 3 || value > 255u)
                return false;
            ++text;
        }
        out[i] = (uint8_t)value;
        if (i < 3) {
            if (*text != '.')
                return false;
            ++text;
        }
    }
    if (*text != '\0')
        return false;
    memcpy(ip, out, 4);
    return true;
}
