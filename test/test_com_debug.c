/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "serial/com_debug.h"
#include "fw_webmisc_vectors.h"
#include "test.h"

struct blocking_log {
    int calls;
    bool last;
};
static void set_blocking(void *ctx, bool b)
{
    struct blocking_log *l = ctx;
    l->calls++;
    l->last = b;
}

static void make(struct com_debug *d, struct blocking_log *l)
{
    memset(l, 0, sizeof *l);
    struct com_debug_hal hal = {l, set_blocking};
    com_debug_init(d, &hal);
}

static void test_hex_line_matches_reference_formats(void)
{
    struct com_debug d;
    struct blocking_log l;
    make(&d, &l);
    const uint8_t data[] = {0x01, 0xab, 0xff};
    char out[128];
    char want[128];
    int n = snprintf(want, sizeof want, FW_WEB_TRACE_HEAD, 2, 'T');
    for (size_t i = 0; i < sizeof data; ++i)
        n += fw_snprintf(want + n, sizeof want - (size_t)n, FW_WEB_TRACE_HEX, data[i]);
    snprintf(want + n, sizeof want - (size_t)n, FW_WEB_TRACE_TAIL, 3);
    CHECK(com_debug_format(&d, 2, 'T', data, sizeof data, 0, 0, out, sizeof out) > 0);
    CHECK_EQ_STR(want, out);
    CHECK_EQ_STR("COM2-TX: 01 ab ff [3]\n", out);
}

static void test_ascii_and_stamp(void)
{
    struct com_debug d;
    struct blocking_log l;
    make(&d, &l);
    com_debug_set_ascii(&d, 1, true);
    com_debug_set_timestamp(&d, true);
    char out[128];
    com_debug_format(&d, 1, 'R', (const uint8_t *)"FA0;", 4, 42, 0, out, sizeof out);
    char want[128];
    int n = snprintf(want, sizeof want, FW_WEB_TRACE_STAMP, 42u);
    n += snprintf(want + n, sizeof want - (size_t)n, FW_WEB_TRACE_HEAD, 1, 'R');
    for (int i = 0; i < 4; ++i)
        n += snprintf(want + n, sizeof want - (size_t)n, FW_WEB_TRACE_CHAR, "FA0;"[i]);
    snprintf(want + n, sizeof want - (size_t)n, FW_WEB_TRACE_TAIL, 4);
    CHECK_EQ_STR(want, out);
    CHECK_EQ_STR("[00042] COM1-RX: FA0;[4]\n", out);
    /* the ASCII switch is per port */
    com_debug_format(&d, 0, 'T', (const uint8_t *)"A", 1, 7, 0, out, sizeof out);
    CHECK_EQ_STR("[00007] COM0-TX: 41 [1]\n", out);
}

static void test_mode2_short_dump(void)
{
    struct com_debug d;
    struct blocking_log l;
    make(&d, &l);
    uint8_t data[40];
    for (size_t i = 0; i < sizeof data; ++i)
        data[i] = (uint8_t)i;
    char out[256];
    com_debug_format(&d, 3, 'T', data, 40, 0, COM_DEBUG_MODE_SHORT_DUMP, out, sizeof out);
    CHECK(strstr(out, "18 ...[40]\n") != NULL); /* byte 24 (0x18) is the last one shown */
    CHECK(strstr(out, "19 ") == NULL);
    char ellipsis[8];
    snprintf(ellipsis, sizeof ellipsis, "%s", FW_WEB_TRACE_ELLIPSIS);
    CHECK(strstr(out, ellipsis) != NULL);
    com_debug_format(&d, 3, 'T', data, 25, 0, COM_DEBUG_MODE_SHORT_DUMP, out, sizeof out); /* exactly 25: still cut */
    CHECK(strstr(out, "18 ...[25]\n") != NULL);
    com_debug_format(&d, 3, 'T', data, 24, 0, COM_DEBUG_MODE_SHORT_DUMP, out, sizeof out); /* 24: no ellipsis */
    CHECK(strstr(out, "...") == NULL);
    com_debug_format(&d, 3, 'T', data, 40, 0, 0, out, sizeof out); /* other modes dump everything */
    CHECK(strstr(out, "27 [40]\n") != NULL);
}

static void test_long_frames_are_clamped_and_truncation_reported(void)
{
    struct com_debug d;
    struct blocking_log l;
    make(&d, &l);
    static uint8_t big[600];
    memset(big, 0x5a, sizeof big);
    static char out[4096];
    CHECK(com_debug_format(&d, 1, 'T', big, sizeof big, 0, 0, out, sizeof out) > 0);
    CHECK(strstr(out, "[600]\n") != NULL);
    CHECK_EQ_INT(255, (int)((strlen(out) - strlen("COM1-TX: ") - strlen("[600]\n")) / 3));
    char small[16];
    CHECK_EQ_INT(0, (int)com_debug_format(&d, 1, 'T', big, 10, 0, 0, small, sizeof small));
    CHECK_EQ_STR("", small);
    CHECK_EQ_INT(0, (int)com_debug_format(&d, 1, 'T', big, 10, 0, 0, small, 0));
}

static void test_switches(void)
{
    struct com_debug d;
    struct blocking_log l;
    make(&d, &l);
    CHECK(!com_debug_wants_trace(&d, 1, 0));
    CHECK(com_debug_wants_trace(&d, 1, 3)); /* debug level 3 traces everything */
    com_debug_set_trace(&d, 2, true, 0);
    CHECK(com_debug_wants_trace(&d, 2, 0));
    CHECK(!com_debug_wants_trace(&d, 1, 2));
    CHECK(com_debug_get_trace(&d, 2));
    com_debug_set_trace(&d, 7, true, 0); /* out of range acts as COM3 */
    CHECK(com_debug_get_trace(&d, 3));
    CHECK_EQ_INT(0, l.calls);
    com_debug_set_trace(&d, 0, true, 1);
    CHECK_EQ_INT(0, l.calls);
    com_debug_set_trace(&d, 0, true, COM_DEBUG_MODE_PORT0_BLOCKING);
    CHECK_EQ_INT(1, l.calls);
    CHECK(!l.last);
    com_debug_set_trace(&d, 0, false, COM_DEBUG_MODE_PORT0_BLOCKING);
    CHECK(l.last);
    com_debug_set_trace(&d, 1, true, COM_DEBUG_MODE_PORT0_BLOCKING); /* only COM0 couples */
    CHECK_EQ_INT(2, l.calls);
    com_debug_set_ascii(&d, 3, true);
    CHECK(com_debug_get_ascii(&d, 3));
    CHECK(!com_debug_get_ascii(&d, 2));
    com_debug_set_timestamp(&d, true);
    CHECK(com_debug_get_timestamp(&d));
}

static void test_hex_decode(void)
{
    uint8_t out[8];
    CHECK_EQ_INT(3, (int)com_debug_hex_decode("0aFf7e", out, sizeof out));
    CHECK_EQ_INT(0x0a, out[0]);
    CHECK_EQ_INT(0xff, out[1]);
    CHECK_EQ_INT(0x7e, out[2]);
    CHECK_EQ_INT(1, (int)com_debug_hex_decode("41&x", out, sizeof out)); /* stops at the first non-hex */
    CHECK_EQ_INT(0, (int)com_debug_hex_decode("4", out, sizeof out));    /* lone digit is not a pair */
    CHECK_EQ_INT(0, (int)com_debug_hex_decode("zz", out, sizeof out));
    CHECK_EQ_INT(2, (int)com_debug_hex_decode("01020304", out, 2));      /* capacity */
}

int main(void)
{
    RUN(test_hex_line_matches_reference_formats);
    RUN(test_ascii_and_stamp);
    RUN(test_mode2_short_dump);
    RUN(test_long_frames_are_clamped_and_truncation_reported);
    RUN(test_switches);
    RUN(test_hex_decode);
    return test_report("com_debug");
}
