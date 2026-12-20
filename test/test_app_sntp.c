/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Application wiring of the SNTP client: socket, clock and 1 s slot. */
#include <stdint.h>
#include <string.h>

#include "app/app_sntp.h"
#include "test.h"

struct fake {
    unsigned opens, closes, sends;
    enum platform_socket socket;
    uint16_t port;
    uint8_t ip[4];
    uint8_t packet[SNTP_PACKET_LEN];
    unsigned rtc_writes;
    struct rtc_time rtc;
    char log[256];
};

static bool net_open(void *c, enum platform_socket s, uint16_t port, uint8_t tos)
{
    struct fake *f = c;

    (void)tos;
    ++f->opens;
    f->socket = s;
    f->port = port;
    return true;
}
static void net_close(void *c, enum platform_socket s) { (void)s; ++((struct fake *)c)->closes; }
static bool net_send(void *c, enum platform_socket s, const uint8_t ip[4], uint16_t port, const uint8_t *d, size_t n)
{
    struct fake *f = c;

    CHECK_EQ_INT(PLATFORM_SOCKET_SNTP, s);
    CHECK_EQ_INT(123, port);
    CHECK_EQ_INT(SNTP_PACKET_LEN, n);
    memcpy(f->ip, ip, 4);
    memcpy(f->packet, d, n < sizeof f->packet ? n : sizeof f->packet);
    ++f->sends;
    return true;
}
static void sys_rtc_write(void *c, const struct rtc_time *t)
{
    struct fake *f = c;

    f->rtc = *t;
    ++f->rtc_writes;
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

static void rig(struct app_sntp *t, struct fake *f)
{
    memset(f, 0, sizeof *f);
    net = (struct platform_net_hal){ .ctx = f, .udp_open = net_open, .udp_close = net_close, .udp_send = net_send };
    sys = (struct platform_system_hal){ .ctx = f, .rtc_write = sys_rtc_write, .log = sys_log };
    app_sntp_init(t, &net, &sys);
    t->log = tag_log;
    t->log_ctx = f;
}

static const uint8_t SERVER[4] = { 10, 0, 0, 1 };

static void test_request_after_the_first_delay_goes_out_on_port_123(void)
{
    struct app_sntp t;
    struct fake f;

    rig(&t, &f);
    app_sntp_configure(&t, SERVER, 1, 3, 600);
    CHECK(strstr(f.log, "sntp: server 10.0.0.1, zone 1 h, first in 3 s, every 600 s") != NULL);
    app_sntp_tick(&t);
    app_sntp_tick(&t);
    CHECK_EQ_INT(0, f.opens);
    app_sntp_tick(&t);
    CHECK_EQ_INT(1, f.opens);
    CHECK_EQ_INT(PLATFORM_SOCKET_SNTP, f.socket);
    CHECK_EQ_INT(123, f.port);
    CHECK_EQ_INT(1, f.sends);
    CHECK_EQ_INT(0x23, f.packet[0]);
    CHECK(memcmp(f.ip, SERVER, 4) == 0);
}

static void test_reply_sets_the_clock_with_the_zone_and_frees_the_socket(void)
{
    struct app_sntp t;
    struct fake f;
    uint8_t reply[SNTP_PACKET_LEN] = { 0 };
    const uint32_t ntp = 0xeecb73b0u;     /* 2026-12-15 08:07:12 UTC */

    rig(&t, &f);
    app_sntp_request(&t, SERVER);
    reply[40] = (uint8_t)(ntp >> 24);
    reply[41] = (uint8_t)(ntp >> 16);
    reply[42] = (uint8_t)(ntp >> 8);
    reply[43] = (uint8_t)ntp;
    app_sntp_receive(&t, (uint8_t[]){ 10, 0, 0, 9 }, reply, sizeof reply);   /* not the server asked */
    CHECK_EQ_INT(0, f.rtc_writes);
    app_sntp_receive(&t, SERVER, reply, sizeof reply);
    CHECK_EQ_INT(1, f.rtc_writes);
    CHECK_EQ_INT(1, f.closes);
    CHECK_EQ_INT(2026, f.rtc.year);
    CHECK_EQ_INT(12, f.rtc.month);
    CHECK_EQ_INT(15, f.rtc.day);
    CHECK_EQ_INT(8, f.rtc.hour);      /* zone 0: sntp_configure was not called */
    CHECK_EQ_INT(7, f.rtc.minute);
    CHECK_EQ_INT(12, f.rtc.second);
    CHECK_EQ_INT(2, f.rtc.weekday);
    CHECK_EQ_INT(348, f.rtc.yearday);
    CHECK(strstr(f.log, "sntp: clock set to 2026-12-15 08:07:12") != NULL);
}

static void test_missing_clock_driver_is_tolerated(void)
{
    struct app_sntp t;
    struct fake f;
    uint8_t reply[SNTP_PACKET_LEN] = { 0 };

    rig(&t, &f);
    sys.rtc_write = NULL;
    app_sntp_request(&t, SERVER);
    reply[40] = 0xe8;
    reply[41] = 0xfb;
    app_sntp_receive(&t, SERVER, reply, sizeof reply);
    CHECK_EQ_INT(0, f.rtc_writes);
}

int main(void)
{
    RUN(test_request_after_the_first_delay_goes_out_on_port_123);
    RUN(test_reply_sets_the_clock_with_the_zone_and_frees_the_socket);
    RUN(test_missing_clock_driver_is_tolerated);
    return test_report("app_sntp");
}
