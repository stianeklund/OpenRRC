/* SPDX-License-Identifier: GPL-3.0-or-later */
/* RTC field masks. */
#include "fw_rtc_vectors.h"
#include "io/rtc_time.h"
#include "test.h"

static void test_fields_follow_the_register_layout(void)
{
    /* 2026-12-15 08:07:20, Tuesday (2), day of year 349 */
    const uint32_t ctime0 = (2u << 24) | (8u << 16) | (7u << 8) | 20u;
    const uint32_t ctime1 = (2026u << 16) | (12u << 8) | 15u;
    const struct rtc_time t = rtc_time_from_ctime(ctime0, ctime1, 349u);

    CHECK_EQ_INT(2026, t.year);
    CHECK_EQ_INT(12, t.month);
    CHECK_EQ_INT(15, t.day);
    CHECK_EQ_INT(8, t.hour);
    CHECK_EQ_INT(7, t.minute);
    CHECK_EQ_INT(20, t.second);
    CHECK_EQ_INT(2, t.weekday);
    CHECK_EQ_INT(349, t.yearday);
}

static void test_reserved_bits_are_masked(void)
{
    const struct rtc_time t = rtc_time_from_ctime(0xf8c0c0c0u, 0xf000e0e0u, 0xfffff000u);

    CHECK_EQ_INT(0, t.second);
    CHECK_EQ_INT(0, t.minute);
    CHECK_EQ_INT(0, t.hour);
    CHECK_EQ_INT(0, t.weekday);
    CHECK_EQ_INT(0, t.day);
    CHECK_EQ_INT(0, t.month);
    CHECK_EQ_INT(0, t.year);
    CHECK_EQ_INT(0, t.yearday);
}

static void test_clock_counts_as_set_after_2006(void)
{
    struct rtc_time t = rtc_time_from_ctime(0, 2000u << 16, 0);

    CHECK(!rtc_time_is_set(&t));      /* the start-up default */
    t.year = 2006;
    CHECK(!rtc_time_is_set(&t));
    t.year = 2007;
    CHECK(rtc_time_is_set(&t));
}

/* Reference vectors for the RTC field conversion. */
static void test_fields_match_reference_vectors(void)
{
    for (unsigned i = 0; i < sizeof FW_RTC_VECTORS / sizeof FW_RTC_VECTORS[0]; ++i) {
        const struct fw_rtc_vector *v = &FW_RTC_VECTORS[i];
        const struct rtc_time t = rtc_time_from_ctime(v->ctime0, v->ctime1, v->ctime2);

        CHECK_EQ_INT(v->year, t.year);
        CHECK_EQ_INT(v->month, t.month);
        CHECK_EQ_INT(v->day, t.day);
        CHECK_EQ_INT(v->hour, t.hour);
        CHECK_EQ_INT(v->minute, t.minute);
        CHECK_EQ_INT(v->second, t.second);
        CHECK_EQ_INT(v->weekday, t.weekday);
        CHECK_EQ_INT(v->yearday, t.yearday);
        CHECK_EQ_INT(v->is_set, rtc_time_is_set(&t));
    }
}

int main(void)
{
    RUN(test_fields_match_reference_vectors);
    RUN(test_fields_follow_the_register_layout);
    RUN(test_reserved_bits_are_masked);
    RUN(test_clock_counts_as_set_after_2006);
    return test_report("rtc_time");
}
