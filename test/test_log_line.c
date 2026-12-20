/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "util/log_line.h"

#include <stdio.h>
#include <string.h>

static int test_failures;
#define CHECK(c) do { if (!(c)) { fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c); ++test_failures; } } while (0)

static void test_columns(void)
{
    char line[96];
    CHECK(log_line_format(line, sizeof line, 12345, LOG_SIP, LOG_INFO, "registered 10.0.0.100") == 47);
    CHECK(strcmp(line, "[   12.345] sip    info   registered 10.0.0.100") == 0);
    log_line_format(line, sizeof line, 12502, LOG_RTP, LOG_WARN, "jitter 38 ms");
    CHECK(strcmp(line, "[   12.502] rtp    warn   jitter 38 ms") == 0);
    log_line_format(line, sizeof line, 14010, LOG_FLASH, LOG_ERROR, "write failed at 0x0800");
    CHECK(strcmp(line, "[   14.010] flash  error  write failed at 0x0800") == 0);
    log_line_format(line, sizeof line, 7, LOG_RADIO, LOG_DEBUG, "ts590 power on");
    CHECK(strcmp(line, "[    0.007] radio  debug  ts590 power on") == 0);
    CHECK(strlen("[    0.007] radio  debug  ") == LOG_LINE_PREFIX);
}

static void test_edges(void)
{
    char line[96];
    log_line_format(line, sizeof line, 4294967295u, LOG_IO, LOG_TRACE, NULL);   /* five wide: wraps after 99999 s */
    CHECK(strcmp(line, "[94967.295] io     trace  ") == 0);
    log_line_format(line, sizeof line, 99999999u, LOG_IO, LOG_INFO, "");
    CHECK(strcmp(line, "[99999.999] io     info   ") == 0);
    log_line_format(line, sizeof line, 0, (enum log_sub)99, (enum log_level)9, "x");   /* out of range: clamped */
    CHECK(strcmp(line, "[    0.000] sys    trace  x") == 0);
    char small[LOG_LINE_PREFIX + 3];
    CHECK(log_line_format(small, sizeof small, 1000, LOG_SYS, LOG_INFO, "long") == LOG_LINE_PREFIX + 2);
    CHECK(strcmp(small, "[    1.000] sys    info   lo") == 0);
    CHECK(log_line_format(small, LOG_LINE_PREFIX, 0, LOG_SYS, LOG_INFO, "x") == 0 && small[0] == '\0');
    CHECK(log_line_format(small, 0, 0, LOG_SYS, LOG_INFO, "x") == 0);
    log_line_format(line, sizeof line, 0, LOG_NET, LOG_INFO, "\r\nMC listening\n");   /* old line breaks dropped */
    CHECK(strcmp(line, "[    0.000] net    info   MC listening") == 0);
    log_line_format(line, sizeof line, 0, LOG_NET, LOG_INFO, "\n");
    CHECK(strcmp(line, "[    0.000] net    info   ") == 0);
}

static void test_filter(void)
{
    CHECK(log_line_wanted(0, LOG_ERROR) && log_line_wanted(0, LOG_WARN) && log_line_wanted(0, LOG_INFO));
    CHECK(!log_line_wanted(0, LOG_DEBUG) && !log_line_wanted(0, LOG_TRACE));
    CHECK(log_line_wanted(1, LOG_DEBUG) && !log_line_wanted(1, LOG_TRACE));
    CHECK(log_line_wanted(2, LOG_TRACE) && log_line_wanted(3, LOG_TRACE));
}

int main(void)
{
    test_columns();
    test_edges();
    test_filter();
    if (test_failures)
        fprintf(stderr, "log_line: %d failure(s)\n", test_failures);
    else
        printf("log_line: OK\n");
    return test_failures != 0;
}
