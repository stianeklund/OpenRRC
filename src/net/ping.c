/* SPDX-License-Identifier: GPL-3.0-or-later */
/* ICMP echo watchdog. */
#include "net/ping.h"
#include "util/fmt.h"

#include <string.h>

static void log_line(const struct ping *p, const char *text)
{
    if (p->hal.log != NULL)
        p->hal.log(p->hal.ctx, LOG_TAG(LOG_NET, LOG_INFO), text);
}

static void log_ip(const struct ping *p, const char *prefix, const uint8_t ip[4], const char *suffix)
{
    char text[PING_LOG_MAX];
    fmt_snprintf(text, sizeof text, "%s%u.%u.%u.%u%s", prefix, ip[0], ip[1], ip[2], ip[3], suffix);
    log_line(p, text);
}

void ping_init(struct ping *p, const struct ping_hal *hal)
{
    memset(p, 0, sizeof *p);
    p->hal = *hal;
    p->round_trip_ms = PING_NO_REPLY;
}

uint16_t ping_checksum(const uint8_t *data, size_t len)
{
    uint32_t sum = 0;
    for (size_t i = 0; i + 1 < len; i += 2)
        sum += (uint32_t)((data[i] << 8) | data[i + 1]);
    if ((len & 1u) != 0)
        sum += (uint32_t)data[len - 1] << 8;
    while ((sum >> 16) != 0)
        sum = (sum & 0xffffu) + (sum >> 16);
    return (uint16_t)~sum;
}

void ping_configure(struct ping *p, const uint8_t ip[4], uint16_t interval_s, uint16_t start_delay_s,
                    uint8_t fail_limit)
{
    char text[PING_LOG_MAX];
    const unsigned every_s = interval_s != 0 ? interval_s : 1u;   /* the interval the pinger runs at: 0 means 1 s */
    fmt_snprintf(text, sizeof text, " every %u s, start in %u s, max %u misses\n", every_s, start_delay_s, fail_limit);
    log_ip(p, "ping: target ", ip, text);
    if (ip[0] == 0) {
        log_line(p, "ping: invalid target address, not started\n");
        return;
    }
    memcpy(p->target, ip, sizeof p->target);
    p->interval_s = (uint16_t)every_s;
    p->countdown_s = start_delay_s < PING_MIN_START_DELAY_S ? PING_MIN_START_DELAY_S : start_delay_s;
    p->fail_limit = fail_limit;
    if (!p->opened) {
        if (p->hal.open != NULL && p->hal.open(p->hal.ctx))
            p->opened = true;
        else
            log_line(p, "ping: cannot open the ICMP socket\n");
    }
}

uint8_t ping_enable(struct ping *p, uint8_t mode)
{
    if (mode == PING_QUERY)
        return p->mode;
    if (!p->opened)
        mode = PING_OFF;
    char text[PING_LOG_MAX];
    fmt_snprintf(text, sizeof text, "ping: mode %u\n", mode);
    log_line(p, text);
    p->round_trip_ms = PING_NO_REPLY;
    p->mode = mode;
    p->failures = 0;
    return mode;
}

static void send_request(struct ping *p)
{
    uint8_t packet[PING_PACKET_LEN];
    log_ip(p, "ping: request to ", p->target, "\n");
    ++p->sequence;
    packet[0] = PING_ICMP_ECHO_REQUEST;
    packet[1] = 0;
    packet[2] = 0;
    packet[3] = 0;
    packet[4] = (uint8_t)(PING_IDENTIFIER >> 8);
    packet[5] = (uint8_t)PING_IDENTIFIER;
    packet[6] = (uint8_t)(p->sequence >> 8);
    packet[7] = (uint8_t)p->sequence;
    for (unsigned i = 0; i < PING_PAYLOAD_LEN; ++i)
        packet[8 + i] = (uint8_t)i;
    uint16_t sum = ping_checksum(packet, sizeof packet);
    packet[2] = (uint8_t)(sum >> 8);
    packet[3] = (uint8_t)sum;
    if (p->hal.send != NULL)
        (void)p->hal.send(p->hal.ctx, p->target, packet, sizeof packet);
    p->sent_ms = p->hal.now_ms != NULL ? p->hal.now_ms(p->hal.ctx) : 0;
}

void ping_tick(struct ping *p)
{
    if (p->mode == PING_OFF)
        return;
    --p->countdown_s;
    if (p->awaiting) {
        if (p->replied) {
            p->awaiting = false;
            p->failures = 0;
        } else {
            /* wait for the reply during the first seconds after the request */
            if ((int)p->interval_s - PING_REPLY_WAIT_S <= (int)p->countdown_s && p->countdown_s != 0)
                return;
            if (p->failures != 0xff)
                ++p->failures;
            p->awaiting = false;
            char text[PING_LOG_MAX];
            fmt_snprintf(text, sizeof text, "ping: no reply (%u in a row)\n", p->failures);
            log_line(p, text);
            if (p->mode == PING_REBOOT && p->failures >= p->fail_limit) {
                log_line(p, "ping: too many missed replies, restarting\n");
                if (p->hal.reset_delayed != NULL)
                    p->hal.reset_delayed(p->hal.ctx, PING_RESET_DELAY_MS, PING_RESET_REASON);
            }
        }
    }
    if (p->countdown_s == 0) {
        p->countdown_s = p->interval_s;
        p->replied = false;
        p->awaiting = true;
        send_request(p);
    }
}

bool ping_receive(struct ping *p, const uint8_t *packet, size_t len, const uint8_t src[4])
{
    if (len < PING_IP_HEADER_MIN)
        return false;
    size_t header = (size_t)(packet[0] & 0x0fu) * 4u;
    if (header < PING_IP_HEADER_MIN || len < header + 8u)
        return false;
    const uint8_t *icmp = packet + header;
    uint16_t id = (uint16_t)((icmp[4] << 8) | icmp[5]);
    uint16_t seq = (uint16_t)((icmp[6] << 8) | icmp[7]);
    if (icmp[0] != PING_ICMP_ECHO_REPLY || id != PING_IDENTIFIER || seq != p->sequence)   /* only an echo reply to the current request counts */
        return false;
    p->replied = true;
    uint32_t now = p->hal.now_ms != NULL ? p->hal.now_ms(p->hal.ctx) : 0;
    p->round_trip_ms = (uint16_t)(now - p->sent_ms);
    char text[PING_LOG_MAX];
    fmt_snprintf(text, sizeof text, " in %u ms\n", (unsigned)p->round_trip_ms);
    log_ip(p, "ping: reply from ", src, text);
    return true;
}

enum ping_state ping_state(const struct ping *p)
{
    if (p->mode == PING_OFF)
        return PING_STATE_OFF;
    if (p->failures != 0)
        return PING_STATE_FAILING;
    if (p->round_trip_ms == PING_NO_REPLY)
        return PING_STATE_WAITING;
    return PING_STATE_OK;
}

uint16_t ping_round_trip_ms(const struct ping *p)
{
    return p->round_trip_ms;
}
