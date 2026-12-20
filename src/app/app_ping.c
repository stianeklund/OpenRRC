/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "app/app_ping.h"

#include <string.h>

enum { ICMP_NO_PORT = 0 };

static bool hal_open(void *ctx)
{
    const struct app_ping *t = ctx;

    return t->net->udp_open(t->net->ctx, PLATFORM_SOCKET_PING, ICMP_NO_PORT, 0);
}

static bool hal_send(void *ctx, const uint8_t ip[4], const uint8_t *icmp, size_t len)
{
    const struct app_ping *t = ctx;

    return t->net->udp_send(t->net->ctx, PLATFORM_SOCKET_PING, ip, ICMP_NO_PORT, icmp, len);
}

static uint32_t hal_now_ms(void *ctx)
{
    const struct app_ping *t = ctx;

    return *t->tick_counter;
}

static void hal_reset_delayed(void *ctx, uint32_t delay_ms, uint8_t reason)
{
    const struct app_ping *t = ctx;

    t->sys->reset_after(t->sys->ctx, delay_ms, reason);
}

static void hal_log(void *ctx, uint8_t tag, const char *line)
{
    const struct app_ping *t = ctx;

    if (t->log != NULL)
        t->log(t->log_ctx, tag, line);
}

void app_ping_init(struct app_ping *t, const struct platform_net_hal *net, const struct platform_system_hal *sys, const uint32_t *tick_counter)
{
    const struct ping_hal hal = { t, hal_open, hal_send, hal_now_ms, hal_reset_delayed, hal_log };

    memset(t, 0, sizeof *t);
    t->net = net;
    t->sys = sys;
    t->tick_counter = tick_counter;
    ping_init(&t->client, &hal);
}

void app_ping_start(struct app_ping *t, const uint8_t ip[4], uint16_t interval_s, uint16_t start_delay_s, uint8_t fail_limit, uint8_t mode)
{
    ping_configure(&t->client, ip, interval_s, start_delay_s, fail_limit);
    (void)ping_enable(&t->client, mode);
}

void app_ping_tick(struct app_ping *t) { ping_tick(&t->client); }

void app_ping_receive(struct app_ping *t, const uint8_t src_ip[4], const uint8_t *packet, size_t len)
{
    (void)ping_receive(&t->client, packet, len, src_ip);
}
