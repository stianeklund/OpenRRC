/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "util/text_find.h"

#include <stddef.h>

char *text_find(const char *haystack, const char *needle)
{
    for (;; ++haystack) {
        size_t i = 0;
        while (needle[i] != '\0' && haystack[i] == needle[i])
            ++i;
        if (needle[i] == '\0')
            return (char *)haystack;
        if (haystack[i] == '\0')
            return NULL;   /* the haystack ended inside a partial match: no later start can fit the needle either */
    }
}
