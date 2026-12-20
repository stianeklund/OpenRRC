/* SPDX-License-Identifier: GPL-3.0-or-later */
/* SNTP client. */
#include "net/sntp.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "test.h"

static struct sntp sntp;
static char log_text[512];
static unsigned opens, closes, sends;
static uint8_t sent_ip[4];
static uint8_t sent_packet[SNTP_PACKET_LEN];
static struct rtc_time rtc;
static unsigned rtc_sets;
static bool open_ok;

static bool h_open(void *c) { (void)c; ++opens; return open_ok; }
static void h_close(void *c) { (void)c; ++closes; }
static void h_send(void *c, const uint8_t ip[4], const uint8_t *d, size_t n)
{
    (void)c;
    ++sends;
    memcpy(sent_ip, ip, 4);
    if (n == sizeof sent_packet)
        memcpy(sent_packet, d, n);
}
static void h_rtc(void *c, const struct rtc_time *t) { (void)c; rtc = *t; ++rtc_sets; }
static void h_log(void *c, uint8_t tag, const char *t) {
    (void)tag; (void)c; strncat(log_text, t, sizeof log_text - strlen(log_text) - 1); }

static const uint8_t SERVER[4] = {192, 168, 1, 10};

static void setup(void)
{
    struct sntp_hal hal = {NULL, h_open, h_close, h_send, h_rtc, h_log};
    sntp_init(&sntp, &hal);
    log_text[0] = '\0';
    opens = closes = sends = rtc_sets = 0;
    open_ok = true;
}

static void tick_n(unsigned n)
{
    for (unsigned i = 0; i < n; ++i)
        sntp_tick(&sntp);
}

static void reply_with(uint8_t out[SNTP_PACKET_LEN], uint32_t ntp)
{
    memset(out, 0, SNTP_PACKET_LEN);
    out[0] = 0x24;
    out[SNTP_TRANSMIT_OFFSET] = (uint8_t)(ntp >> 24);
    out[SNTP_TRANSMIT_OFFSET + 1] = (uint8_t)(ntp >> 16);
    out[SNTP_TRANSMIT_OFFSET + 2] = (uint8_t)(ntp >> 8);
    out[SNTP_TRANSMIT_OFFSET + 3] = (uint8_t)ntp;
}

static void test_time_conversion_against_libc(void)
{
    /* compare with the C library's gmtime for a spread of instants (zone 0 and signed zones) */
    static const int8_t zones[] = {0, 1, -5, 12, -12};
    for (unsigned zi = 0; zi < sizeof zones; ++zi) {
        for (int64_t unix_s = -86400LL * 400; unix_s < 2000000000LL; unix_s += 86400LL * 37 + 12345) {
            int64_t shifted = unix_s + (int64_t)zones[zi] * 3600;
            if (shifted < 0)
                continue;
            time_t tt = (time_t)shifted;
            struct tm *g = gmtime(&tt);
            uint32_t ntp = (uint32_t)(unix_s + SNTP_NTP_TO_UNIX);
            if (unix_s < -(int64_t)SNTP_NTP_TO_UNIX)
                continue;
            struct rtc_time t = sntp_time_from_ntp(ntp, zones[zi]);
            CHECK_EQ_INT(g->tm_year + 1900, t.year);
            CHECK_EQ_INT(g->tm_mon + 1, t.month);
            CHECK_EQ_INT(g->tm_mday, t.day);
            CHECK_EQ_INT(g->tm_hour, t.hour);
            CHECK_EQ_INT(g->tm_min, t.minute);
            CHECK_EQ_INT(g->tm_sec, t.second);
            CHECK_EQ_INT(g->tm_wday, t.weekday);
            CHECK_EQ_INT(g->tm_yday, t.yearday);
        }
    }
}

/* The conversion as it was written with 64-bit arithmetic. The firmware now avoids 64-bit division (libgcc's __divdi3);
 * the results must not change for any NTP value or zone byte. */
static void reference_civil_from_days(int64_t days, int64_t *year, unsigned *month, unsigned *day)
{
    int64_t z = days + 719468;
    int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    unsigned doe = (unsigned)(z - era * 146097);
    unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = (int64_t)yoe + era * 400;
    unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    unsigned mp = (5 * doy + 2) / 153;
    *day = doy - (153 * mp + 2) / 5 + 1;
    *month = mp < 10 ? mp + 3 : mp - 9;
    *year = y + (*month <= 2 ? 1 : 0);
}

static struct rtc_time reference_time_from_ntp(uint32_t ntp_seconds, int8_t zone_hours)
{
    int64_t era_offset = (ntp_seconds & 0x80000000u) == 0 ? 0x100000000LL : 0;
    int64_t unix_s = (int64_t)ntp_seconds + era_offset - (int64_t)SNTP_NTP_TO_UNIX + (int64_t)zone_hours * 3600;
    int64_t days = unix_s >= 0 ? unix_s / 86400 : -((-unix_s + 86399) / 86400);
    int64_t rem = unix_s - days * 86400;
    int64_t year;
    unsigned month, day;
    reference_civil_from_days(days, &year, &month, &day);
    static const unsigned CUM[2][13] = {{0, 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334},
                                        {0, 0, 31, 60, 91, 121, 152, 182, 213, 244, 274, 305, 335}};
    bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    struct rtc_time t;
    t.year = (uint16_t)year;
    t.month = (uint8_t)month;
    t.day = (uint8_t)day;
    t.hour = (uint8_t)(rem / 3600);
    t.minute = (uint8_t)((rem % 3600) / 60);
    t.second = (uint8_t)(rem % 60);
    int64_t wd = (days + 4) % 7;
    t.weekday = (uint8_t)(wd < 0 ? wd + 7 : wd);
    t.yearday = (uint16_t)(CUM[leap ? 1 : 0][month] + day - 1);
    return t;
}

static bool same_time(const struct rtc_time *a, const struct rtc_time *b)
{
    return a->year == b->year && a->month == b->month && a->day == b->day && a->hour == b->hour &&
           a->minute == b->minute && a->second == b->second && a->weekday == b->weekday && a->yearday == b->yearday;
}

static void check_against_reference(uint32_t ntp, int8_t zone, unsigned *mismatches)
{
    struct rtc_time want = reference_time_from_ntp(ntp, zone);
    struct rtc_time got = sntp_time_from_ntp(ntp, zone);
    if (!same_time(&want, &got)) {
        if (*mismatches < 5)
            printf("  ntp %lu zone %d: %u-%u-%u %u:%u:%u, reference %u-%u-%u %u:%u:%u\n", (unsigned long)ntp, zone,
                   got.year, got.month, got.day, got.hour, got.minute, got.second, want.year, want.month, want.day,
                   want.hour, want.minute, want.second);
        ++*mismatches;
    }
}

/* The whole 32-bit range in steps of 65537 s plus the era and day edges, for the extreme zone bytes and every zone of
 * -24..24 hours. */
static void test_conversion_matches_the_64_bit_reference(void)
{
    static const uint32_t edges[] = {0u, 1u, 86399u, 86400u, 0x7fffffffu, 0x80000000u, 0x80000001u, 0xffffffffu,
                                     SNTP_NTP_TO_UNIX - 1u, SNTP_NTP_TO_UNIX, SNTP_NTP_TO_UNIX + 1u};
    unsigned mismatches = 0;
    for (int zone = -128; zone <= 127; ++zone) {
        if (zone > -127 && zone < 126 && (zone < -24 || zone > 24))
            continue;
        for (unsigned i = 0; i < sizeof edges / sizeof edges[0]; ++i)
            for (int d = -2; d <= 2; ++d)
                check_against_reference(edges[i] + (uint32_t)(d * 3600), (int8_t)zone, &mismatches);
        for (uint32_t k = 0; k < 65536u; ++k)
            check_against_reference(k * 65537u, (int8_t)zone, &mismatches);
    }
    CHECK_EQ_INT(0, mismatches);
}

static void test_known_instant(void)
{
    /* 2026-12-14 09:30:15 UTC = unix 1797240615 -> NTP 4005019815 */
    uint32_t ntp = (uint32_t)(1797240615ull + SNTP_NTP_TO_UNIX);
    struct rtc_time t = sntp_time_from_ntp(ntp, 0);
    CHECK_EQ_INT(2026, t.year);
    CHECK_EQ_INT(12, t.month);
    CHECK_EQ_INT(14, t.day);
    CHECK_EQ_INT(9, t.hour);
    CHECK_EQ_INT(30, t.minute);
    CHECK_EQ_INT(15, t.second);
    CHECK_EQ_INT(1, t.weekday);             /* Monday */
    CHECK_EQ_INT(347, t.yearday);
    t = sntp_time_from_ntp(ntp, 2);
    CHECK_EQ_INT(11, t.hour);
    t = sntp_time_from_ntp(ntp, -10);
    CHECK_EQ_INT(23, t.hour);
    CHECK_EQ_INT(13, t.day);
}

static void test_era_one(void)
{
    /* NTP 100 s after the 2036 rollover: 2036-02-07 06:28:16 UTC + 100 s */
    struct rtc_time t = sntp_time_from_ntp(100u, 0);
    CHECK_EQ_INT(2036, t.year);
    CHECK_EQ_INT(2, t.month);
    CHECK_EQ_INT(7, t.day);
    CHECK_EQ_INT(6, t.hour);
    CHECK_EQ_INT(29, t.minute);
    CHECK_EQ_INT(56, t.second);
    CHECK_EQ_INT(4, t.weekday);               /* Thursday */
    /* the last second of era 0 */
    t = sntp_time_from_ntp(0xffffffffu, 0);
    CHECK_EQ_INT(2036, t.year);
    CHECK_EQ_INT(6, t.hour);
    CHECK_EQ_INT(28, t.minute);
    CHECK_EQ_INT(15, t.second);
}

static void test_configure_filters_and_logs(void)
{
    setup();
    static const uint8_t bad0[4] = {0, 1, 2, 3};
    static const uint8_t bad255[4] = {255, 1, 2, 3};
    sntp_configure(&sntp, bad0, 1, 30, 86400);
    sntp_configure(&sntp, bad255, 1, 30, 86400);
    CHECK_EQ_STR("", log_text);
    CHECK_EQ_INT(0, (long long)sntp.countdown_s);
    sntp_configure(&sntp, SERVER, -3, 30, 21600);
    CHECK_EQ_STR("sntp: server 192.168.1.10, zone -3 h, first in 30 s, every 21600 s\n", log_text);
    CHECK_EQ_INT(30, (long long)sntp.countdown_s);
    CHECK_EQ_INT(21600, sntp.period_s);
    CHECK_EQ_INT(-3, sntp.zone_hours);
    sntp_configure(&sntp, SERVER, -3, 30, 65535);
    CHECK_EQ_INT(65535, sntp.period_s);
    sntp_configure(&sntp, SERVER, -3, 30, 86400);  /* above 16 bits: clamped, not wrapped to 20864 */
    CHECK_EQ_INT(65535, sntp.period_s);
}

static void test_schedule_and_timeout(void)
{
    setup();
    sntp_configure(&sntp, SERVER, 0, 30, 21600);
    log_text[0] = '\0';
    tick_n(29);
    CHECK_EQ_INT(0, sends);
    sntp_tick(&sntp);
    CHECK_EQ_INT(1, sends);
    CHECK_EQ_INT(1, opens);
    CHECK_EQ_STR("sntp: request sent\n", log_text);
    CHECK(memcmp(sent_ip, SERVER, 4) == 0);
    CHECK_EQ_INT(0x23, sent_packet[0]);
    for (unsigned i = 1; i < SNTP_PACKET_LEN; ++i)
        CHECK_EQ_INT(0, sent_packet[i]);
    /* request armed the wait at 5, the same tick already counted it down to 4: error 4 ticks later */
    log_text[0] = '\0';
    tick_n(3);
    CHECK_EQ_STR("", log_text);
    sntp_tick(&sntp);
    CHECK_EQ_STR("sntp: no reply from the server\n", log_text);
    tick_n(10);
    CHECK_EQ_STR("sntp: no reply from the server\n", log_text);          /* once */
    /* the next request comes one period after the first */
    unsigned before = sends;
    tick_n(21600 - 14 - 1);
    CHECK_EQ_INT(before, sends);
    sntp_tick(&sntp);
    CHECK_EQ_INT(before + 1, sends);
    CHECK_EQ_INT(1, opens);                          /* the socket stayed open: no reply closed it */
}

static void test_reply_sets_rtc_and_closes_socket(void)
{
    setup();
    sntp_configure(&sntp, SERVER, 2, 1, 600);
    tick_n(1);
    uint8_t pkt[SNTP_PACKET_LEN];
    reply_with(pkt, (uint32_t)(1797240615ull + SNTP_NTP_TO_UNIX));
    log_text[0] = '\0';
    CHECK(sntp_receive(&sntp, SERVER, pkt, sizeof pkt));
    CHECK_EQ_STR("sntp: clock set to 2026-12-14 11:30:15\n", log_text);
    CHECK_EQ_INT(1, rtc_sets);
    CHECK_EQ_INT(11, rtc.hour);
    CHECK_EQ_INT(347, rtc.yearday);
    CHECK_EQ_INT(1, closes);
    CHECK_EQ_INT(0, sntp.pending_s);                 /* no "no reply" line afterwards */
    tick_n(10);
    CHECK(strstr(log_text, "sntp: no reply") == NULL);
    /* the next period reopens the socket */
    tick_n(600);
    CHECK_EQ_INT(2, opens);
}

static void test_reply_filters(void)
{
    setup();
    sntp_configure(&sntp, SERVER, 0, 1, 600);
    tick_n(1);
    uint8_t pkt[SNTP_PACKET_LEN];
    reply_with(pkt, 4000000000u);
    static const uint8_t other[4] = {10, 0, 0, 1};
    CHECK(!sntp_receive(&sntp, other, pkt, sizeof pkt));      /* wrong source (deviation D2) */
    CHECK(!sntp_receive(&sntp, SERVER, pkt, 43));              /* too short (deviation D1) */
    reply_with(pkt, 0);
    CHECK(!sntp_receive(&sntp, SERVER, pkt, sizeof pkt));      /* unsynchronised server (deviation D3) */
    CHECK_EQ_INT(0, rtc_sets);
    CHECK_EQ_INT(0, closes);
}

static void test_console_request_with_other_server(void)
{
    setup();
    static const uint8_t other[4] = {10, 0, 0, 1};
    sntp_request(&sntp, other);
    CHECK_EQ_INT(1, sends);
    CHECK(memcmp(sent_ip, other, 4) == 0);
    uint8_t pkt[SNTP_PACKET_LEN];
    reply_with(pkt, 4000000000u);
    CHECK(sntp_receive(&sntp, other, pkt, sizeof pkt));
}

static void test_open_failure_and_stop(void)
{
    setup();
    open_ok = false;
    sntp_request(&sntp, SERVER);
    CHECK_EQ_STR("sntp: cannot open the UDP socket\n", log_text);
    CHECK_EQ_INT(0, sends);
    CHECK_EQ_INT(0, sntp.pending_s);
    sntp_configure(&sntp, SERVER, 0, 5, 100);
    sntp_stop(&sntp);
    tick_n(200);
    CHECK_EQ_INT(0, sends);
}

int main(void)
{
    RUN(test_time_conversion_against_libc);
    RUN(test_conversion_matches_the_64_bit_reference);
    RUN(test_known_instant);
    RUN(test_era_one);
    RUN(test_configure_filters_and_logs);
    RUN(test_schedule_and_timeout);
    RUN(test_reply_sets_rtc_and_closes_socket);
    RUN(test_reply_filters);
    RUN(test_console_request_with_other_server);
    RUN(test_open_failure_and_stop);
    return test_report("sntp");
}
