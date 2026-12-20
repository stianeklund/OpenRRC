/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "app/app_udp_test.h"

#include <string.h>

enum {
    SEND_ANY_PORT = 0,
    BIND_FAILED = -1
};

static bool hal_listen_create(void *ctx)
{
    (void)ctx;
    return true;                    /* the platform socket exists from the start; the bind opens it */
}

/* The address is ignored and no multicast group is joined (no datagram for a group address can arrive on a plain LAN without a join).
 * The platform opens a socket on any address, so the listener sees datagrams sent to the unit itself, which is what the tool is for. */
static int hal_listen_bind(void *ctx, const uint8_t ip[4], uint16_t port)
{
    const struct app_udp_test *t = ctx;

    (void)ip;
    return t->net->udp_open(t->net->ctx, PLATFORM_SOCKET_UDP_TEST_RECEIVE, port, 0) ? 0 : BIND_FAILED;
}

static void hal_listen_close(void *ctx)
{
    const struct app_udp_test *t = ctx;

    t->net->udp_close(t->net->ctx, PLATFORM_SOCKET_UDP_TEST_RECEIVE);
}

static bool hal_send_create(void *ctx)
{
    const struct app_udp_test *t = ctx;

    return t->net->udp_open(t->net->ctx, PLATFORM_SOCKET_UDP_TEST_SEND, SEND_ANY_PORT, 0);
}

static int hal_send(void *ctx, const uint8_t ip[4], uint16_t port, const uint8_t *data, size_t len)
{
    const struct app_udp_test *t = ctx;

    return t->net->udp_send(t->net->ctx, PLATFORM_SOCKET_UDP_TEST_SEND, ip, port, data, len) ? 0 : UDP_CMD_SEND_NO_BUFFER;
}

static void hal_send_close(void *ctx)
{
    const struct app_udp_test *t = ctx;

    t->net->udp_close(t->net->ctx, PLATFORM_SOCKET_UDP_TEST_SEND);
}

/* The wait polls the stack and idles once per requested millisecond: the application loop cannot be re-entered from a console dialog. */
static void hal_delay_ms(void *ctx, uint32_t ms)
{
    const struct app_udp_test *t = ctx;

    for (uint32_t i = 0; i < ms; ++i) {
        t->net->poll(t->net->ctx);
        t->sys->idle(t->sys->ctx);
    }
}

static void hal_log(void *ctx, uint8_t tag, const char *line)
{
    const struct app_udp_test *t = ctx;

    if (t->log != NULL)
        t->log(t->log_ctx, tag, line);
}

void app_udp_test_init(struct app_udp_test *t, const struct platform_net_hal *net, const struct platform_system_hal *sys)
{
    const struct udp_cmd_hal hal = { t, hal_listen_create, hal_listen_bind, hal_listen_close, hal_send_create, hal_send, hal_send_close,
                                     hal_delay_ms, hal_log };

    memset(t, 0, sizeof *t);
    t->net = net;
    t->sys = sys;
    udp_cmd_init(&t->cmd, &hal);
}

void app_udp_test_receive(struct app_udp_test *t, const uint8_t *data, size_t len, uint16_t src_port)
{
    udp_cmd_receive(&t->cmd, data, len, src_port);
}
