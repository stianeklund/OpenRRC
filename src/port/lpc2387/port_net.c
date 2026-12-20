/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "port/lpc2387/port_net.h"

#include "net/net_glue.h"
#include "port/lpc2387/port_console.h"
#include "port/lpc2387/port_eth_clock.h"
#include "port/lpc2387/port_lwip.h"
#include "port/lpc2387/port_wifi.h"

static struct net_glue g_glue;
static const struct app *g_app;
static struct eth_tx_slot g_tx_slot;

static bool ref_clock_running(void *ctx)
{
    (void)ctx;
    return port_eth_ref_clock_running(g_app->hw_rev);
}

/* The Wi-Fi driver's clock: the 1 ms tick's Wi-Fi counter (TIMER2), read free-running. */
static void wifi_log(const char *text) { app_log(g_app, LOG_TAG(LOG_NET, LOG_INFO), text); }

static uint32_t wifi_now_ms(void)
{
    return *(const volatile uint32_t *)&g_app->timers.wifi_ms;
}

static bool wifi_start(void *ctx)
{
    (void)ctx;
    return port_wifi_start(g_app->hw_rev, wifi_now_ms, wifi_log);
}

static void deliver(void *ctx, enum platform_socket socket, const uint8_t src_ip[4], uint16_t src_port, const uint8_t *data, size_t len)
{
    (void)ctx;
    app_udp_rx((struct app *)(uintptr_t)g_app, socket, src_ip, src_port, data, len);
}

static bool lwip_tx_begin(void *ctx, size_t len)
{
    (void)ctx;
    return net_glue_tx_begin(&g_glue, len, &g_tx_slot);
}

static void lwip_tx_write(void *ctx, const uint8_t *data, size_t len)
{
    (void)ctx;
    net_glue_tx_write(&g_glue, &g_tx_slot, data, len);
}

static void lwip_tx_commit(void *ctx)
{
    (void)ctx;
    net_glue_tx_commit(&g_glue, &g_tx_slot);
}

static void lwip_deliver(void *ctx, enum platform_socket socket, const uint8_t src_ip[4], uint16_t src_port, const uint8_t *data, size_t len)
{
    (void)ctx;
    port_net_udp_rx(socket, src_ip, src_port, data, len);
}

static void lwip_log(void *ctx, uint8_t tag, const char *line)
{
    (void)ctx;
    app_log(g_app, tag, line);
}

void port_net_fill(struct platform_net_hal *hal, struct app *app)
{
    const struct port_lwip_env lwip_env = {
        .ctx = NULL,
        .tx_begin = lwip_tx_begin,
        .tx_write = lwip_tx_write,
        .tx_commit = lwip_tx_commit,
        .deliver = lwip_deliver,
        .log = lwip_log,
    };
    const struct net_glue_env env = {
        .eth = &app->eth,
        .eth_running = &app->eth_running,
        .deliver = deliver,
        .ref_clock_running = ref_clock_running,
        .ctx = NULL,
        .rx_buf = NULL,
        .rx_buf_cap = 0,
    };

    g_app = app;
    net_glue_init(&g_glue, &env, port_lwip_ops(&lwip_env));
    net_glue_fill(&g_glue, hal);
    hal->wifi_start = wifi_start;
}

void port_net_set_stack(const struct net_stack_ops *ops) { g_glue.ops = ops; }

bool port_net_transmit(const uint8_t *frame, size_t len) { return net_glue_transmit(&g_glue, frame, len); }

void port_net_udp_rx(enum platform_socket socket, const uint8_t src_ip[4], uint16_t src_port, const uint8_t *data, size_t len)
{
    net_glue_udp_rx(&g_glue, socket, src_ip, src_port, data, len);
}

void port_net_tick_100ms(void) { net_glue_tick_100ms(&g_glue); }
void port_net_tick_1s(void) { net_glue_tick_1s(&g_glue); }
