/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "app/app_stun.h"

#include <string.h>

#include "util/ipv4.h"

static bool hal_local_address(void *ctx, uint8_t ip[4])
{
    const struct app_stun *s = ctx;

    return s->net->local_address(s->net->ctx, ip);
}

static bool hal_socket_open(void *ctx, uint16_t local_port)
{
    const struct app_stun *s = ctx;

    return s->net->udp_open(s->net->ctx, PLATFORM_SOCKET_STUN, local_port, 0);
}

static void hal_socket_close(void *ctx)
{
    const struct app_stun *s = ctx;

    s->net->udp_close(s->net->ctx, PLATFORM_SOCKET_STUN);
}

static bool hal_send(void *ctx, const uint8_t ip[4], uint16_t port, const uint8_t *data, size_t len)
{
    const struct app_stun *s = ctx;

    return s->net->udp_send(s->net->ctx, PLATFORM_SOCKET_STUN, ip, port, data, len);
}

static void hal_dns_request(void *ctx, const char *host)
{
    const struct app_stun *s = ctx;

    s->net->dns_request(s->net->ctx, host);
}

static bool hal_dns_idle(void *ctx)
{
    const struct app_stun *s = ctx;

    return s->net->dns_idle != NULL ? s->net->dns_idle(s->net->ctx) : true;
}

static bool hal_dns_lookup(void *ctx, const char *host, uint8_t ip[4])
{
    const struct app_stun *s = ctx;

    if (ipv4_parse(host, ip))
        return true;
    if (s->net->dns_lookup != NULL)
        return s->net->dns_lookup(s->net->ctx, host, ip);
    return s->net->dns_result(s->net->ctx, ip);
}

/* MD5 of the 1 ms counter; a port should supply a CSPRNG instead. */
static void hal_random_tid(void *ctx, uint8_t tid[STUN_TID_LEN])
{
    const struct app_stun *s = ctx;

    stun_tid_from_counter(*s->tick_counter, tid);
}

static void hal_log(void *ctx, uint8_t tag, const char *line)
{
    const struct app_stun *s = ctx;

    if (s->log != NULL)
        s->log(s->log_ctx, tag, line);
}

static void hal_print(void *ctx, const char *text)
{
    const struct app_stun *s = ctx;

    if (s->sys->print != NULL)
        s->sys->print(s->sys->ctx, text);
}

void app_stun_init(struct app_stun *s, const struct platform_net_hal *net, const struct platform_system_hal *sys,
                   const uint32_t *tick_counter, uint8_t debug_level)
{
    const struct stun_hal hal = {s,
                                 hal_local_address,
                                 hal_socket_open,
                                 hal_socket_close,
                                 hal_send,
                                 hal_dns_request,
                                 hal_dns_idle,
                                 hal_dns_lookup,
                                 hal_random_tid,
                                 hal_log,
                                 hal_print};

    memset(s, 0, sizeof *s);
    s->net = net;
    s->sys = sys;
    s->tick_counter = tick_counter;
    stun_client_init(&s->client, &hal, debug_level);
    s->endpoints.client = &s->client;
    s->endpoints.sip_id = s->endpoints.audio_id = s->endpoints.cmd_id = -1;
}

void app_stun_start(struct app_stun *s, const char *server, uint16_t sip_port, uint16_t audio_port,
                    uint16_t cmd_port)
{
    stun_endpoints_start(&s->endpoints, &s->client, server, sip_port, audio_port, cmd_port);
}

void app_stun_tick(struct app_stun *s) { stun_client_tick(&s->client); }

void app_stun_receive(struct app_stun *s, const uint8_t *data, size_t len)
{
    stun_client_receive(&s->client, data, len);
}

bool app_stun_complete(const struct app_stun *s) { return stun_endpoints_done(&s->endpoints); }

struct app_stun_result app_stun_result(const struct app_stun *s)
{
    const struct app_stun_result r = { s->endpoints.nat_type, s->endpoints.sip_port, s->endpoints.audio_port,
                                       s->endpoints.cmd_port };

    return r;
}
