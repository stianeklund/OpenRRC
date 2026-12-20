/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Calendar time of the LPC2387 real-time clock. Pure field handling:
 * the register accesses belong to the port. */
#ifndef RRC_IO_RTC_TIME_H
#define RRC_IO_RTC_TIME_H

#include <stdbool.h>
#include <stdint.h>

/* Fields in the order of the register writes when the clock is set. */
struct rtc_time {
    uint16_t year;     /* full year */
    uint8_t month;     /* 1..12 */
    uint8_t day;       /* 1..31 */
    uint8_t hour;
    uint8_t minute;
    uint8_t second;
    uint8_t weekday;   /* 0 = Sunday */
    uint16_t yearday;  /* struct tm tm_yday (0 = 1 January) is stored in the day-of-year register, which counts from 1 */
};

enum {
    RTC_YEAR_SET_AFTER = 2006   /* the clock counts as "set" when the year is above 0x7d6; the unit's reset default is 2000 */
};

/* Splits the three consolidated time registers (CTIME0..2, UM10211) into fields. */
struct rtc_time rtc_time_from_ctime(uint32_t ctime0, uint32_t ctime1, uint32_t ctime2);

/* The clock has been set since power-up. */
bool rtc_time_is_set(const struct rtc_time *t);

#endif
