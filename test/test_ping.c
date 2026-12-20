/* SPDX-License-Identifier: GPL-3.0-or-later */
/* ICMP echo watchdog. */
#include "net/ping.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "test.h"

static const uint8_t TARGET[4] = {8, 8, 4, 4};

static struct ping ping;
static char log_text[1024];
static uint8_t last_packet[PING_PACKET_LEN];
static unsigned sent;
static uint32_t now;
static bool open_ok;
static unsigned opens;
static unsigned resets;
static uint32_t reset_delay;
static uint8_t reset_reason;
static uint8_t last_ip[4];

static bool h_open(void *c)
{
    (void)c;
    ++opens;
    return open_ok;
}
static bool h_send(void *c, const uint8_t ip[4], const uint8_t *data, size_t len)
{
    (void)c;
    memcpy(last_ip, ip, 4);
    if (len == sizeof last_packet)
        memcpy(last_packet, data, len);
    ++sent;
    return true;
}
static uint32_t h_now(void *c)
{
    (void)c;
    return now;
}
static void h_reset(void *c, uint32_t ms, uint8_t reason)
{
    (void)c;
    ++resets;
    reset_delay = ms;
    reset_reason = reason;
}
static void h_log(void *c, uint8_t tag, const char *t)
{
    (void)tag;
    (void)c;
    strncat(log_text, t, sizeof log_text - strlen(log_text) - 1);
}

static void setup(void)
{
    struct ping_hal hal = {NULL, h_open, h_send, h_now, h_reset, h_log};
    ping_init(&ping, &hal);
    log_text[0] = '\0';
    sent = 0;
    now = 1000;
    open_ok = true;
    opens = 0;
    resets = 0;
}

static void tick_n(unsigned n)
{
    for (unsigned i = 0; i < n; ++i)
        ping_tick(&ping);
}

/* A reply as the raw endpoint delivers it: IPv4 header (IHL 5) + ICMP echo reply. */
static size_t make_reply(uint8_t *out, uint16_t id, uint16_t seq, unsigned ihl_words)
{
    size_t header = ihl_words * 4u;
    memset(out, 0, header + 40);
    out[0] = (uint8_t)(0x40u | ihl_words);
    uint8_t *icmp = out + header;
    icmp[0] = PING_ICMP_ECHO_REPLY;
    icmp[4] = (uint8_t)(id >> 8);
    icmp[5] = (uint8_t)id;
    icmp[6] = (uint8_t)(seq >> 8);
    icmp[7] = (uint8_t)seq;
    return header + 40;
}

static void test_checksum(void)
{
    /* RFC 1071 example: words 0001 f203 f4f5 f6f7 sum to ddf2 -> checksum 220d */
    const uint8_t rfc[] = {0x00, 0x01, 0xf2, 0x03, 0xf4, 0xf5, 0xf6, 0xf7};
    CHECK_EQ_INT(0x220d, ping_checksum(rfc, sizeof rfc));
    const uint8_t odd[] = {0x12, 0x34, 0x56};
    CHECK_EQ_INT((uint16_t)~0x6834u, ping_checksum(odd, sizeof odd));
}

static void test_configure_rules(void)
{
    setup();
    static const uint8_t zero[4] = {0, 1, 2, 3};
    ping_configure(&ping, zero, 5, 20, 3);
    CHECK_EQ_STR("ping: target 0.1.2.3 every 5 s, start in 20 s, max 3 misses\nping: invalid target address, not started\n", log_text);
    CHECK_EQ_INT(0, opens);
    CHECK_EQ_INT(PING_STATE_OFF, ping_state(&ping));

    log_text[0] = '\0';
    ping_configure(&ping, TARGET, 0, 3, 3);
    CHECK_EQ_STR("ping: target 8.8.4.4 every 1 s, start in 3 s, max 3 misses\n", log_text);
    CHECK_EQ_INT(1, ping.interval_s);                 /* zero interval -> 1 s */
    CHECK_EQ_INT(10, ping.countdown_s);               /* short start delay -> 10 s */
    CHECK_EQ_INT(1, opens);
    ping_configure(&ping, TARGET, 7, 11, 3);
    CHECK_EQ_INT(1, opens);                           /* opened once */
    CHECK_EQ_INT(7, ping.interval_s);
    CHECK_EQ_INT(11, ping.countdown_s);

    /* an endpoint that cannot be created is reported and mode requests fall back to off */
    setup();
    open_ok = false;
    ping_configure(&ping, TARGET, 5, 20, 3);
    CHECK(strstr(log_text, "ping: cannot open the ICMP socket\n") != NULL);
    CHECK_EQ_INT(PING_OFF, ping_enable(&ping, PING_COUNT));
    CHECK_EQ_INT(PING_OFF, ping_enable(&ping, PING_QUERY));
}

static void test_enable_and_query(void)
{
    setup();
    ping_configure(&ping, TARGET, 5, 10, 3);
    log_text[0] = '\0';
    CHECK_EQ_INT(PING_COUNT, ping_enable(&ping, PING_COUNT));
    CHECK_EQ_STR("ping: mode 1\n", log_text);
    CHECK_EQ_INT(PING_COUNT, ping_enable(&ping, PING_QUERY));
    CHECK_EQ_INT(PING_STATE_WAITING, ping_state(&ping));
    CHECK_EQ_INT(PING_NO_REPLY, ping_round_trip_ms(&ping));
    CHECK_EQ_INT(PING_REBOOT, ping_enable(&ping, PING_REBOOT));
    CHECK_EQ_INT(PING_OFF, ping_enable(&ping, PING_OFF));
    tick_n(50);
    CHECK_EQ_INT(0, sent);                            /* disabled: nothing runs */
}

static void test_request_content_and_reply(void)
{
    setup();
    ping_configure(&ping, TARGET, 5, 10, 3);
    (void)ping_enable(&ping, PING_COUNT);
    log_text[0] = '\0';
    tick_n(9);
    CHECK_EQ_INT(0, sent);
    ping_tick(&ping);
    CHECK_EQ_INT(1, sent);
    CHECK_EQ_STR("ping: request to 8.8.4.4\n", log_text);
    CHECK(memcmp(last_ip, TARGET, 4) == 0);
    CHECK_EQ_INT(8, last_packet[0]);
    CHECK_EQ_INT(0, last_packet[1]);
    CHECK_EQ_INT(0xaf, last_packet[4]);
    CHECK_EQ_INT(0xaf, last_packet[5]);
    CHECK_EQ_INT(0, last_packet[6]);
    CHECK_EQ_INT(1, last_packet[7]);
    for (unsigned i = 0; i < 32; ++i)
        CHECK_EQ_INT(i, last_packet[8 + i]);
    CHECK_EQ_INT(0, ping_checksum(last_packet, sizeof last_packet));   /* a valid ICMP checksum sums to zero */

    /* the reply arrives 37 ms later */
    now += 37;
    uint8_t reply[60];
    size_t n = make_reply(reply, 0xafaf, 1, 5);
    log_text[0] = '\0';
    CHECK(ping_receive(&ping, reply, n, TARGET));
    CHECK_EQ_STR("ping: reply from 8.8.4.4 in 37 ms\n", log_text);
    CHECK_EQ_INT(37, ping_round_trip_ms(&ping));
    CHECK_EQ_INT(PING_STATE_OK, ping_state(&ping));

    /* the next tick clears the outstanding flag without a failure */
    ping_tick(&ping);
    CHECK_EQ_INT(0, ping.failures);
    CHECK(!ping.awaiting);
    CHECK_EQ_INT(PING_STATE_OK, ping_state(&ping));
}

static void test_receive_filters(void)
{
    setup();
    ping_configure(&ping, TARGET, 5, 10, 3);
    (void)ping_enable(&ping, PING_COUNT);
    tick_n(10);
    uint8_t reply[80];
    size_t n = make_reply(reply, 0xafae, 1, 5);
    CHECK(!ping_receive(&ping, reply, n, TARGET));           /* wrong identifier */
    n = make_reply(reply, 0xafaf, 2, 5);
    CHECK(!ping_receive(&ping, reply, n, TARGET));           /* stale sequence */
    n = make_reply(reply, 0xafaf, 1, 5);
    CHECK(!ping_receive(&ping, reply, 10, TARGET));          /* truncated */
    CHECK(!ping_receive(&ping, reply, 27, TARGET));          /* header only + 7 bytes */
    n = make_reply(reply, 0xafaf, 1, 5);
    reply[20] = PING_ICMP_ECHO_REQUEST;
    CHECK(!ping_receive(&ping, reply, n, TARGET));           /* an echo request carrying the same identifier is not the answer */
    n = make_reply(reply, 0xafaf, 1, 8);                     /* IP options: the ICMP part moves */
    CHECK(ping_receive(&ping, reply, n, TARGET));
}

static void test_timeouts_and_reboot(void)
{
    setup();
    ping_configure(&ping, TARGET, 5, 10, 2);
    (void)ping_enable(&ping, PING_REBOOT);
    tick_n(10);                                              /* request 1 at t=10 */
    CHECK_EQ_INT(1, sent);
    log_text[0] = '\0';
    tick_n(2);                                               /* t=11, 12: still waiting */
    CHECK_EQ_INT(0, ping.failures);
    ping_tick(&ping);                                        /* t=13: interval-2 > countdown -> time-out */
    CHECK_EQ_INT(1, ping.failures);
    CHECK_EQ_STR("ping: no reply (1 in a row)\n", log_text);
    CHECK_EQ_INT(PING_STATE_FAILING, ping_state(&ping));
    CHECK_EQ_INT(0, resets);
    tick_n(2);                                               /* t=14, 15: request 2 sent at t=15 */
    CHECK_EQ_INT(2, sent);
    CHECK_EQ_INT(2, last_packet[7]);
    log_text[0] = '\0';
    tick_n(3);                                               /* t=18: second time-out reaches the limit */
    CHECK_EQ_INT(2, ping.failures);
    CHECK_EQ_STR("ping: no reply (2 in a row)\nping: too many missed replies, restarting\n", log_text);
    CHECK_EQ_INT(1, resets);
    CHECK_EQ_INT(1000, (long long)reset_delay);
    CHECK_EQ_INT(6, reset_reason);

    /* a reply resets the failure count */
    tick_n(2);                                               /* request 3 at t=20 */
    uint8_t reply[60];
    size_t n = make_reply(reply, 0xafaf, 3, 5);
    CHECK(ping_receive(&ping, reply, n, TARGET));
    ping_tick(&ping);
    CHECK_EQ_INT(0, ping.failures);
}

static void test_count_mode_never_reboots(void)
{
    setup();
    ping_configure(&ping, TARGET, 5, 10, 1);
    (void)ping_enable(&ping, PING_COUNT);
    tick_n(200);
    CHECK_EQ_INT(0, resets);
    CHECK(ping.failures >= 30);
}

static void test_failure_counter_saturates(void)
{
    setup();
    ping_configure(&ping, TARGET, 1, 10, 255);
    (void)ping_enable(&ping, PING_COUNT);
    tick_n(2000);
    CHECK_EQ_INT(255, ping.failures);
}

static void test_one_second_interval(void)
{
    /* interval 1: interval-2 is -1, so a missing reply is a failure at the next tick */
    setup();
    ping_configure(&ping, TARGET, 1, 10, 5);
    (void)ping_enable(&ping, PING_COUNT);
    tick_n(10);
    CHECK_EQ_INT(1, sent);
    ping_tick(&ping);
    CHECK_EQ_INT(1, ping.failures);
    CHECK_EQ_INT(2, sent);
}

int main(void)
{
    /* OpenRRC wording, not v2.95: the log texts are pinned by the tests below. */
    RUN(test_checksum);
    RUN(test_configure_rules);
    RUN(test_enable_and_query);
    RUN(test_request_content_and_reply);
    RUN(test_receive_filters);
    RUN(test_timeouts_and_reboot);
    RUN(test_count_mode_never_reboots);
    RUN(test_failure_counter_saturates);
    RUN(test_one_second_interval);
    return test_report("ping");
}
