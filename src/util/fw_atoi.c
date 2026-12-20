/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "fw_atoi.h"

#include <stdbool.h>

int32_t fw_atoi(const char *text)
{
    while (*text == ' ' || (*text >= '\t' && *text <= '\r')) {
        ++text;
    }
    bool negative = false;
    if (*text == '+' || *text == '-') {
        negative = *text == '-';
        ++text;
    }
    const uint64_t limit = negative ? UINT64_C(0x80000000) : UINT64_C(0x7fffffff);
    uint64_t value = 0;
    while (*text >= '0' && *text <= '9') {
        value = value * 10u + (uint64_t)(*text - '0');
        if (value > limit) {
            value = limit;
        }
        ++text;
    }
    return negative ? (int32_t)(0u - (uint32_t)value) : (int32_t)value;
}
