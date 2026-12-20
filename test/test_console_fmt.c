/* SPDX-License-Identifier: GPL-3.0-or-later */
/* The console printf and its format conversions. */
#include "app/console_fmt.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "test.h"

static char sink[256];
static void put(void *c, uint8_t ch)
{
    (void)c;
    size_t n = strlen(sink);
    if (n + 1 < sizeof sink) {
        sink[n] = (char)ch;
        sink[n + 1] = '\0';
    }
}

static void test_lf_becomes_crlf_in_both_paths(void)
{
    char buf[64];
    size_t n = console_format(buf, sizeof buf, "Max-Forwards: %u\n", 60u);
    CHECK_EQ_STR("Max-Forwards: 60\r\n", buf);
    CHECK_EQ_INT(18, n);
    n = console_format(buf, sizeof buf, "Content-Length: %u\n\n", 0u);
    CHECK_EQ_STR("Content-Length: 0\r\n\r\n", buf);

    sink[0] = '\0';
    n = console_print(put, NULL, "a\nb\n");
    CHECK_EQ_STR("a\r\nb\r\n", sink);
    CHECK_EQ_INT(6, n);
    /* an explicit CR LF in the format is not protected: the CR stays, an extra CR is added */
    CHECK_EQ_INT(3, console_format(buf, sizeof buf, "\r\n"));
    CHECK_EQ_STR("\r\r\n", buf);
}

static void test_numbers(void)
{
    char b[64];
    console_format(b, sizeof b, "%u.%u.%u.%u", 192u, 168u, 0u, 1u);
    CHECK_EQ_STR("192.168.0.1", b);
    console_format(b, sizeof b, "%02x%02x%02x", 0x0u, 0xabu, 0x5u);
    CHECK_EQ_STR("00ab05", b);
    console_format(b, sizeof b, "%X %lx", 0xBEEFu, 0xFFu);
    CHECK_EQ_STR("beef ff", b);                                 /* hex is always lower case */
    console_format(b, sizeof b, "%d %i %D", (unsigned)-5, 7u, 0u);
    CHECK_EQ_STR("-5 7 0", b);
    console_format(b, sizeof b, "%05d|%05d|% 4d", (unsigned)-42, 42u, 7u);
    CHECK_EQ_STR("-00042|00042|   7", b);                       /* the sign comes before the padding */
    console_format(b, sizeof b, "%lu %lu", 4000000000u, 0u);
    CHECK_EQ_STR("4000000000 0", b);
    console_format(b, sizeof b, "%d", 0x80000000u);
    CHECK_EQ_STR("-2147483648", b);
    console_format(b, sizeof b, "%08x", 0xdeadbeefu);
    CHECK_EQ_STR("deadbeef", b);                                /* width is a minimum */
    console_format(b, sizeof b, "%0d|%0x", 5u, 255u);           /* flag without a width digit */
    CHECK_EQ_STR("5|ff", b);
}

static void test_strings_chars_and_oddities(void)
{
    char b[64];
    console_format(b, sizeof b, "%s=%c%c", "mode", (unsigned)'x', (unsigned)'y');
    CHECK_EQ_STR("mode=xy", b);
    console_format(b, sizeof b, "100%% %q", 1u);
    CHECK_EQ_STR("100% q", b);                                  /* unknown conversions are copied, no argument used */
    /* a width digit without a 0/space flag is the conversion character itself */
    console_format(b, sizeof b, "%5d|%u", 9u);
    CHECK_EQ_STR("5d|9", b);
    console_format(b, sizeof b, "tail %");
    CHECK_EQ_STR("tail ", b);
    console_format(b, sizeof b, "%s", (const char *)NULL);
    CHECK_EQ_STR("(null)", b);
    console_format(b, sizeof b, "%c", 10u);
    CHECK_EQ_STR("\r\n", b);
}

static void test_truncation_reports_full_length(void)
{
    char b[8];
    size_t n = console_format(b, sizeof b, "%s", "0123456789");
    CHECK_EQ_INT(10, n);
    CHECK_EQ_STR("0123456", b);
    n = console_format(NULL, 0, "%u", 12345u);
    CHECK_EQ_INT(5, n);
}

int main(void)
{
    RUN(test_lf_becomes_crlf_in_both_paths);
    RUN(test_numbers);
    RUN(test_strings_chars_and_oddities);
    RUN(test_truncation_reports_full_length);
    return test_report("console_fmt");
}
