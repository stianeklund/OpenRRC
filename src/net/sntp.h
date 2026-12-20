/* SPDX-License-Identifier: GPL-3.0-or-later */
/* SNTP client of the RRC-1258. One request per period; the reply sets the real-time clock.
 * The socket and the RTC are reached through struct sntp_hal. */
#ifndef RRC_NET_SNTP_H
#define RRC_NET_SNTP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "io/rtc_time.h"
#include "util/log_line.h"

enum {
    SNTP_PORT = 123,
    SNTP_PACKET_LEN = 48,
    SNTP_REQUEST_FIRST_BYTE = 0x23,       /* LI 0, version 4, mode 3 (client) */
    SNTP_TRANSMIT_OFFSET = 40,            /* transmit timestamp seconds */
    SNTP_MIN_REPLY_LEN = 44,
    SNTP_REPLY_WAIT_S = 5,                /* "no reply" line when no reply arrives within this many ticks */
    SNTP_LOG_MAX = 80
};

#define SNTP_NTP_TO_UNIX 2208988800u   /* seconds from 1900 to 1970 */

struct sntp_hal {
    void *ctx;
    bool (*open)(void *ctx);              /* UDP socket bound to port 123 */
    void (*close)(void *ctx);
    void (*send)(void *ctx, const uint8_t server[4], const uint8_t *data, size_t len);
    void (*set_rtc)(void *ctx, const struct rtc_time *time);
    log_fn log;   /* may be NULL */
};

struct sntp {
    struct sntp_hal hal;
    uint8_t server[4];            /* the configured server */
    uint8_t asked[4];             /* the server of the latest request: replies must come from it */
    int8_t zone_hours;
    uint16_t period_s;            /* repeat time; longer periods are clamped to 65535 s */
    uint32_t countdown_s;         /* 0 = the periodic request is off */
    uint8_t pending_s;            /* seconds the reply is awaited */
    bool socket_open;
};

void sntp_init(struct sntp *s, const struct sntp_hal *hal);

/* Ignored unless the first octet of the server is 1..254. `first_delay_s` is the time to the first request,
 * `period_s` the repeat time, clamped to 65535 s (the period is held in 16 bits). */
void sntp_configure(struct sntp *s, const uint8_t server[4], int8_t zone_hours, uint32_t first_delay_s,
                    uint32_t period_s);

/* Stop the periodic request and drop the wait for a reply. */
void sntp_stop(struct sntp *s);

/* Send one request now (also used by the console, with any server). */
void sntp_request(struct sntp *s, const uint8_t server[4]);

/* Once per second. */
void sntp_tick(struct sntp *s);

/* A datagram arrived on the socket. Returns true if the RTC was set. */
bool sntp_receive(struct sntp *s, const uint8_t src[4], const uint8_t *data, size_t len);

/* NTP seconds (since 1900, 32 bit) plus the zone to calendar fields. A clear top bit is read as
 * era 1 (2036-2104, RFC 4330), so dates past the 2038 limit of a signed 32 bit time_t stay correct. */
struct rtc_time sntp_time_from_ntp(uint32_t ntp_seconds, int8_t zone_hours);

#endif
