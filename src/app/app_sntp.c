/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "app/app_sntp.h"

#include <string.h>

static bool hal_open(void *ctx)
{
    const struct app_sntp *t = ctx;

    return t->net->udp_open(t->net->ctx, PLATFORM_SOCKET_SNTP, SNTP_PORT, 0);
}

static void hal_close(void *ctx)
{
    const struct app_sntp *t = ctx;

    t->net->udp_close(t->net->ctx, PLATFORM_SOCKET_SNTP);
}

static void hal_send(void *ctx, const uint8_t server[4], const uint8_t *data, size_t len)
{
    const struct app_sntp *t = ctx;

    (void)t->net->udp_send(t->net->ctx, PLATFORM_SOCKET_SNTP, server, SNTP_PORT, data, len);
}

static void hal_set_rtc(void *ctx, const struct rtc_time *time)
{
    const struct app_sntp *t = ctx;

    if (t->sys->rtc_write != NULL)
        t->sys->rtc_write(t->sys->ctx, time);
}

static void hal_log(void *ctx, uint8_t tag, const char *line)
{
    const struct app_sntp *t = ctx;

    if (t->log != NULL)
        t->log(t->log_ctx, tag, line);
}

void app_sntp_init(struct app_sntp *t, const struct platform_net_hal *net, const struct platform_system_hal *sys)
{
    const struct sntp_hal hal = { t, hal_open, hal_close, hal_send, hal_set_rtc, hal_log };

    memset(t, 0, sizeof *t);
    t->net = net;
    t->sys = sys;
    sntp_init(&t->client, &hal);
}

void app_sntp_configure(struct app_sntp *t, const uint8_t server[4], int8_t zone_hours, uint32_t first_delay_s, uint32_t period_s)
{
    sntp_configure(&t->client, server, zone_hours, first_delay_s, period_s);
}

void app_sntp_tick(struct app_sntp *t) { sntp_tick(&t->client); }

void app_sntp_request(struct app_sntp *t, const uint8_t server[4]) { sntp_request(&t->client, server); }

void app_sntp_receive(struct app_sntp *t, const uint8_t src_ip[4], const uint8_t *data, size_t len)
{
    (void)sntp_receive(&t->client, src_ip, data, len);
}
