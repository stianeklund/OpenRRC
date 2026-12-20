/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Application wiring of the ping watchdog: raw ICMP socket, 1 ms clock, delayed reset. */
#include <stdint.h>
#include <string.h>

#include "app/app_ping.h"
#include "test.h"

struct fake {
    unsigned opens, sends;
    bool open_ok;
    enum platform_socket socket;
    uint8_t ip[4];
    uint8_t icmp[PING_PACKET_LEN];
    size_t icmp_len;
    unsigned resets;
    uint32_t reset_delay;
    uint8_t reset_reason;
    char log[512];
};

static bool net_open(void *c, enum platform_socket s, uint16_t port, uint8_t tos)
{
    struct fake *f = c;

    (void)port;
    (void)tos;
    ++f->opens;
    f->socket = s;
    return f->open_ok;
}
static bool net_send(void *c, enum platform_socket s, const uint8_t ip[4], uint16_t port, const uint8_t *d, size_t n)
{
    struct fake *f = c;

    CHECK_EQ_INT(PLATFORM_SOCKET_PING, s);
    CHECK_EQ_INT(0, port);
    f->icmp_len = n;
    memcpy(f->icmp, d, n < sizeof f->icmp ? n : sizeof f->icmp);
    memcpy(f->ip, ip, 4);
    ++f->sends;
    return true;
}
static void sys_reset(void *c, uint32_t delay, uint8_t reason)
{
    struct fake *f = c;

    ++f->resets;
    f->reset_delay = delay;
    f->reset_reason = reason;
}
static void sys_log(void *c, const char *line)
{
    struct fake *f = c;

    strncat(f->log, line, sizeof f->log - strlen(f->log) - 1);
}

static void tag_log(void *c, uint8_t tag, const char *line)
{
    (void)tag;
    sys_log(c, line);
}

static struct platform_net_hal net;
static struct platform_system_hal sys;
static uint32_t clock_ms;

static void rig(struct app_ping *t, struct fake *f)
{
    memset(f, 0, sizeof *f);
    f->open_ok = true;
    clock_ms = 1000;
    net = (struct platform_net_hal){ .ctx = f, .udp_open = net_open, .udp_send = net_send };
    sys = (struct platform_system_hal){ .ctx = f, .reset_after = sys_reset, .log = sys_log };
    app_ping_init(t, &net, &sys, &clock_ms);
    t->log = tag_log;
    t->log_ctx = f;
}

static const uint8_t TARGET[4] = { 192, 168, 1, 1 };

/* The IPv4 datagram of the echo reply to the request in `f`. */
static size_t reply_to(const struct fake *f, uint8_t out[20 + PING_PACKET_LEN])
{
    memset(out, 0, 20 + PING_PACKET_LEN);
    out[0] = 0x45;
    out[9] = 1;
    memcpy(&out[20], f->icmp, PING_PACKET_LEN);
    out[20] = PING_ICMP_ECHO_REPLY;
    return 20 + PING_PACKET_LEN;
}

static void test_first_request_goes_out_through_the_raw_socket_after_the_start_delay(void)
{
    struct app_ping t;
    struct fake f;

    rig(&t, &f);
    app_ping_start(&t, TARGET, 5, 10, 3, PING_COUNT);
    CHECK_EQ_INT(1, f.opens);
    CHECK_EQ_INT(PLATFORM_SOCKET_PING, f.socket);
    for (unsigned i = 0; i < 9; ++i)
        app_ping_tick(&t);
    CHECK_EQ_INT(0, f.sends);
    app_ping_tick(&t);
    CHECK_EQ_INT(1, f.sends);
    CHECK(memcmp(f.ip, TARGET, 4) == 0);
    CHECK_EQ_INT(PING_PACKET_LEN, f.icmp_len);
    CHECK_EQ_INT(PING_ICMP_ECHO_REQUEST, f.icmp[0]);
    CHECK_EQ_INT(0xaf, f.icmp[4]);
    CHECK_EQ_INT(0, ping_checksum(f.icmp, PING_PACKET_LEN));
}

static void test_reply_is_timed_with_the_millisecond_counter(void)
{
    struct app_ping t;
    struct fake f;
    uint8_t datagram[20 + PING_PACKET_LEN];
    size_t n;

    rig(&t, &f);
    app_ping_start(&t, TARGET, 5, 10, 3, PING_COUNT);
    for (unsigned i = 0; i < 10; ++i)
        app_ping_tick(&t);
    clock_ms += 12;
    n = reply_to(&f, datagram);
    app_ping_receive(&t, TARGET, datagram, n);
    CHECK_EQ_INT(12, ping_round_trip_ms(&t.client));
    CHECK_EQ_INT(PING_STATE_OK, ping_state(&t.client));
    CHECK(strstr(f.log, "ping: reply from 192.168.1.1 in 12 ms") != NULL);
}

static void test_silence_in_reboot_mode_restarts_the_unit(void)
{
    struct app_ping t;
    struct fake f;

    rig(&t, &f);
    app_ping_start(&t, TARGET, 1, 10, 2, PING_REBOOT);
    for (unsigned i = 0; i < 40 && f.resets == 0; ++i)
        app_ping_tick(&t);
    CHECK_EQ_INT(1, f.resets);
    CHECK_EQ_INT(1000, f.reset_delay);
    CHECK_EQ_INT(6, f.reset_reason);
}

static void test_endpoint_failure_leaves_the_watchdog_off(void)
{
    struct app_ping t;
    struct fake f;

    rig(&t, &f);
    f.open_ok = false;
    app_ping_start(&t, TARGET, 5, 10, 3, PING_COUNT);
    for (unsigned i = 0; i < 20; ++i)
        app_ping_tick(&t);
    CHECK_EQ_INT(0, f.sends);
    CHECK_EQ_INT(PING_STATE_OFF, ping_state(&t.client));
}

int main(void)
{
    RUN(test_first_request_goes_out_through_the_raw_socket_after_the_start_delay);
    RUN(test_reply_is_timed_with_the_millisecond_counter);
    RUN(test_silence_in_reboot_mode_restarts_the_unit);
    RUN(test_endpoint_failure_leaves_the_watchdog_off);
    return test_report("app_ping");
}
