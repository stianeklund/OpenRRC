/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Minimal host test harness: each test executable runs its cases from main()
 * and returns non-zero if any check failed (ctest reads the exit status). */
#ifndef RRC_TEST_H
#define RRC_TEST_H

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* snprintf with the console printf rule that X prints lower-case hex like x. Use it to replay format strings taken from
 * the v2.95 vectors; plain snprintf would print "9E" where the unit prints "9e". */
static inline int fw_snprintf(char *out, size_t cap, const char *fmt, ...)
{
    char lowered[256];
    size_t n = 0;
    int in_conversion = 0;
    va_list ap;
    int r;

    for (const char *c = fmt; *c != '\0' && n + 1 < sizeof lowered; ++c) {
        char ch = *c;
        if (in_conversion) {
            if (strchr("diouxXcspn%", ch) != NULL)
                in_conversion = 0;
            if (ch == 'X')
                ch = 'x';
        } else if (ch == '%') {
            in_conversion = 1;
        }
        lowered[n++] = ch;
    }
    lowered[n] = '\0';
    va_start(ap, fmt);
    r = vsnprintf(out, cap, lowered, ap);
    va_end(ap);
    return r;
}

static int test_failures;

#define CHECK(cond)                                                                \
    do {                                                                           \
        if (!(cond)) {                                                             \
            ++test_failures;                                                       \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #cond); \
        }                                                                          \
    } while (0)

#define CHECK_EQ_INT(expected, actual)                                                    \
    do {                                                                                  \
        long long e_ = (long long)(expected), a_ = (long long)(actual);                   \
        if (e_ != a_) {                                                                   \
            ++test_failures;                                                              \
            fprintf(stderr, "%s:%d: %s: expected %lld, got %lld\n", __FILE__, __LINE__,   \
                    #actual, e_, a_);                                                     \
        }                                                                                 \
    } while (0)

#define CHECK_EQ_STR(expected, actual)                                                     \
    do {                                                                                   \
        const char *e_ = (expected), *a_ = (actual);                                       \
        if (strcmp(e_, a_) != 0) {                                                         \
            ++test_failures;                                                               \
            fprintf(stderr, "%s:%d: %s:\n--- expected\n%s\n--- actual\n%s\n---\n", __FILE__, \
                    __LINE__, #actual, e_, a_);                                            \
        }                                                                                  \
    } while (0)

#define RUN(test_fn) test_fn()

static int test_report(const char *suite)
{
    if (test_failures == 0) {
        printf("%s: OK\n", suite);
        return 0;
    }
    printf("%s: %d failure(s)\n", suite, test_failures);
    return 1;
}

#endif
