/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "io/rtc_time.h"

/* CTIME0: seconds 0..5, minutes 8..13, hours 16..20, day of week 24..26. CTIME1: day of month 0..4, month 8..11, year 16..27.
 * CTIME2: day of year 0..11. */
struct rtc_time rtc_time_from_ctime(uint32_t ctime0, uint32_t ctime1, uint32_t ctime2)
{
    struct rtc_time t;

    t.second = (uint8_t)(ctime0 & 0x3fu);
    t.minute = (uint8_t)((ctime0 >> 8) & 0x3fu);
    t.hour = (uint8_t)((ctime0 >> 16) & 0x1fu);
    t.weekday = (uint8_t)((ctime0 >> 24) & 0x7u);
    t.day = (uint8_t)(ctime1 & 0x1fu);
    t.month = (uint8_t)((ctime1 >> 8) & 0xfu);
    t.year = (uint16_t)((ctime1 >> 16) & 0xfffu);
    t.yearday = (uint16_t)(ctime2 & 0xfffu);
    return t;
}

bool rtc_time_is_set(const struct rtc_time *t) { return t->year > RTC_YEAR_SET_AFTER; }
