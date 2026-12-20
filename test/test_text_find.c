/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "util/text_find.h"

#include <string.h>

#include "test.h"

/* Same answer as the C library's strstr for every start and length of needle taken from a set of texts. */
static void test_matches_strstr(void)
{
    static const char *const texts[] = {
        "",
        "a",
        "aaab",
        "abababc",
        "Content-Type: multipart/form-data; boundary=----WebKitFormBoundary7MA4YWxkTrZu0gW",
        "------WebKitFormBoundary7MA4YWxkTrZu0gW--",
        "HTTP/1.0 200 OK\r\n\r\n<html><body>Current IP Address: 192.0.2.1</body></html>",
    };
    enum { N = sizeof texts / sizeof texts[0] };
    for (unsigned h = 0; h < N; ++h) {
        for (unsigned n = 0; n < N; ++n) {
            const size_t len = strlen(texts[n]);
            for (size_t from = 0; from <= len; ++from) {
                for (size_t to = from; to <= len; ++to) {
                    char needle[128];
                    memcpy(needle, texts[n] + from, to - from);
                    needle[to - from] = '\0';
                    CHECK(text_find(texts[h], needle) == strstr(texts[h], needle));
                }
            }
        }
    }
}

static void test_edges(void)
{
    const char *t = "boundary=xyz";
    CHECK(text_find(t, "") == t);
    CHECK(text_find("", "") != NULL);
    CHECK(text_find("", "a") == NULL);
    CHECK(text_find("ab", "abc") == NULL);
    CHECK(text_find(t, "xyz") == t + 9);
    CHECK(text_find("aaab", "aab") != NULL);
}

int main(void)
{
    RUN(test_matches_strstr);
    RUN(test_edges);
    return test_report("text_find");
}
