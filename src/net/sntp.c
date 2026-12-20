/* SPDX-License-Identifier: GPL-3.0-or-later */
/* SNTP client. */
#include "net/sntp.h"
#include "util/fmt.h"

#include <string.h>

static void log_line(const struct sntp *s, const char *text)
{
    if (s->hal.log != NULL)
        s->hal.log(s->hal.ctx, LOG_TAG(LOG_NET, LOG_INFO), text);
}

void sntp_init(struct sntp *s, const struct sntp_hal *hal)
{
    memset(s, 0, sizeof *s);
    s->hal = *hal;
}

void sntp_configure(struct sntp *s, const uint8_t server[4], int8_t zone_hours, uint32_t first_delay_s,
                    uint32_t period_s)
{
    if (server[0] < 1 || server[0] > 254)
        return;
    char text[SNTP_LOG_MAX];
    fmt_snprintf(text, sizeof text, "sntp: server %u.%u.%u.%u, zone %d h, first in %u s, every %u s\n", server[0], server[1], server[2], server[3],
             (int)zone_hours, (unsigned)first_delay_s, (unsigned)period_s);
    log_line(s, text);
    memcpy(s->server, server, sizeof s->server);
    s->zone_hours = zone_hours;
    s->period_s = period_s > UINT16_MAX ? UINT16_MAX : (uint16_t)period_s;
    s->countdown_s = first_delay_s;
}

void sntp_stop(struct sntp *s)
{
    s->countdown_s = 0;
    s->pending_s = 0;
}

void sntp_request(struct sntp *s, const uint8_t server[4])
{
    if (!s->socket_open) {
        if (s->hal.open == NULL || !s->hal.open(s->hal.ctx)) {
            log_line(s, "sntp: cannot open the UDP socket\n");
            return;
        }
        s->socket_open = true;
    }
    uint8_t packet[SNTP_PACKET_LEN] = {0};
    packet[0] = SNTP_REQUEST_FIRST_BYTE;
    memcpy(s->asked, server, sizeof s->asked);
    if (s->hal.send != NULL)
        s->hal.send(s->hal.ctx, server, packet, sizeof packet);
    s->pending_s = SNTP_REPLY_WAIT_S;
    log_line(s, "sntp: request sent\n");
}

void sntp_tick(struct sntp *s)
{
    if (s->countdown_s != 0) {
        --s->countdown_s;
        if (s->countdown_s == 0) {
            s->countdown_s = s->period_s;
            sntp_request(s, s->server);
        }
    }
    if (s->pending_s != 0) {
        --s->pending_s;
        if (s->pending_s == 0)
            log_line(s, "sntp: no reply from the server\n");
    }
}

/* Days since 1970-01-01 to a civil date (proleptic Gregorian). 32-bit arithmetic: the days of an NTP time stay within
 * about -720..49,000, far inside the range, and a 64-bit division would pull libgcc's __divdi3 into the image. */
static void civil_from_days(int32_t days, int32_t *year, unsigned *month, unsigned *day)
{
    int32_t z = days + 719468;
    int32_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int32_t y = (int32_t)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    *day = doy - (153 * mp + 2) / 5 + 1;
    *month = mp < 10 ? mp + 3 : mp - 9;
    *year = y + (*month <= 2 ? 1 : 0);
}

static bool leap_year(int32_t y)
{
    return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

struct rtc_time sntp_time_from_ntp(uint32_t ntp_seconds, int8_t zone_hours)
{
    /* Unix seconds = ntp_seconds (+ 2^32 in era 1) - SNTP_NTP_TO_UNIX + zone. That needs more than 32 bits, so it is
     * kept as whole days plus seconds: both offsets split exactly into days and a rest, and the seconds are then
     * carried into the days with a floor division. Same result as the 64-bit sum without 64-bit division. */
    enum { DAY_S = 86400, NTP_TO_UNIX_DAYS = 25567, ERA1_DAYS = 49710, ERA1_REST_S = 23296 };
    _Static_assert((uint32_t)NTP_TO_UNIX_DAYS * DAY_S == SNTP_NTP_TO_UNIX, "1900 to 1970 is a whole number of days");
    _Static_assert((uint64_t)ERA1_DAYS * DAY_S + ERA1_REST_S == 0x100000000ull, "2^32 s = ERA1_DAYS days + ERA1_REST_S s");
    int32_t days = (int32_t)(ntp_seconds / DAY_S) - NTP_TO_UNIX_DAYS;
    int32_t secs = (int32_t)(ntp_seconds % DAY_S) + (int32_t)zone_hours * 3600;
    /* RFC 4330 section 3: a clear top bit means the time is in era 1 (2036-2104) */
    if ((ntp_seconds & 0x80000000u) == 0) {
        days += ERA1_DAYS;
        secs += ERA1_REST_S;
    }
    const int32_t carry = secs >= 0 ? secs / DAY_S : -((-secs + DAY_S - 1) / DAY_S);
    days += carry;
    const int32_t rem = secs - carry * DAY_S;
    int32_t year;
    unsigned month, day;
    civil_from_days(days, &year, &month, &day);

    static const unsigned CUM[2][13] = {{0, 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334},
                                        {0, 0, 31, 60, 91, 121, 152, 182, 213, 244, 274, 305, 335}};
    struct rtc_time t;
    t.year = (uint16_t)year;
    t.month = (uint8_t)month;
    t.day = (uint8_t)day;
    t.hour = (uint8_t)(rem / 3600);
    t.minute = (uint8_t)((rem % 3600) / 60);
    t.second = (uint8_t)(rem % 60);
    int32_t wd = (days + 4) % 7;          /* 1970-01-01 was a Thursday */
    t.weekday = (uint8_t)(wd < 0 ? wd + 7 : wd);
    t.yearday = (uint16_t)(CUM[leap_year(year) ? 1 : 0][month] + day - 1);
    return t;
}

bool sntp_receive(struct sntp *s, const uint8_t src[4], const uint8_t *data, size_t len)
{
    if (len < SNTP_MIN_REPLY_LEN || memcmp(src, s->asked, sizeof s->asked) != 0)
        return false;
    uint32_t seconds = ((uint32_t)data[SNTP_TRANSMIT_OFFSET] << 24) | ((uint32_t)data[SNTP_TRANSMIT_OFFSET + 1] << 16) |
                       ((uint32_t)data[SNTP_TRANSMIT_OFFSET + 2] << 8) | data[SNTP_TRANSMIT_OFFSET + 3];
    if (seconds == 0)
        return false;                   /* server not synchronised */
    if (s->socket_open) {
        if (s->hal.close != NULL)
            s->hal.close(s->hal.ctx);
        s->socket_open = false;
    }
    struct rtc_time t = sntp_time_from_ntp(seconds, s->zone_hours);
    char text[SNTP_LOG_MAX];
    fmt_snprintf(text, sizeof text, "sntp: clock set to %d-%02d-%02d %02d:%02d:%02d\n", (int)t.year, t.month, t.day, t.hour, t.minute,
             t.second);
    log_line(s, text);
    if (s->hal.set_rtc != NULL)
        s->hal.set_rtc(s->hal.ctx, &t);
    s->pending_s = 0;
    return true;
}
