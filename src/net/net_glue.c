/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "net/net_glue.h"

#include <string.h>

static struct net_glue *self(void *ctx) { return ctx; }

static bool have_stack(const struct net_glue *g) { return g->ops != NULL; }

static bool stack_busy(const struct net_glue *g) { return g->ops->busy != NULL && g->ops->busy(g->ops->ctx); }

static bool wired_up(const struct net_glue *g)
{
    return g->env.eth_running != NULL && *g->env.eth_running && g->env.eth->link_up && !eth_prefer_pending(g->env.eth);
}

/* ---- platform_net_hal ---- */

static void net_stack_init(void *ctx, const struct platform_net_params *p)
{
    struct net_glue *g = self(ctx);

    g->dhcp_pending = false;
    g->link_reported = false;
    if (have_stack(g))
        (void)g->ops->init(g->ops->ctx, p);
}

static bool net_ref_clock_running(void *ctx)
{
    const struct net_glue *g = self(ctx);

    return g->env.ref_clock_running != NULL && g->env.ref_clock_running(g->env.ctx);
}

/* With DHCP the address comes later: the 100 ms service starts the client once the link is up. */
static void net_netif_configure(void *ctx, const struct platform_net_params *p)
{
    struct net_glue *g = self(ctx);

    if (!have_stack(g))
        return;
    g->ops->configure(g->ops->ctx, p);
    g->dhcp_pending = p->dhcp;
}

static bool net_link_up(void *ctx)
{
    const struct net_glue *g = self(ctx);

    return have_stack(g) && wired_up(g) && g->ops->netif_up(g->ops->ctx);
}

static bool net_local_address(void *ctx, uint8_t ip[4])
{
    const struct net_glue *g = self(ctx);

    return have_stack(g) && g->ops->address(g->ops->ctx, ip);
}

struct rx_reader {
    struct eth_phy *eth;
    const struct eth_rx_slot *slot;
    bool released;
};

static void rx_read_cb(void *ctx, size_t offset, uint8_t *dst, size_t n)
{
    const struct rx_reader *r = ctx;

    (void)eth_rx_read(r->eth, r->slot, offset, dst, n);
}

static void rx_release_cb(void *ctx)
{
    struct rx_reader *r = ctx;

    if (r->released)
        return;
    r->released = true;
    (void)eth_rx_release(r->eth, r->slot);
}

/* Takes up to a full ring of descriptors per call, so a burst of four frames is not left behind. */
static void net_poll(void *ctx)
{
    struct net_glue *g = self(ctx);

    if (!have_stack(g) || g->env.eth_running == NULL || !*g->env.eth_running || stack_busy(g))
        return;
    for (unsigned i = 0; i < NET_GLUE_RX_BURST; ++i) {
        struct eth_rx_frame frame;

        if (g->ops->input_rx != NULL) {
            struct eth_rx_slot slot;

            if (eth_rx_peek(g->env.eth, &slot, &frame) != ETH_OK || frame.outcome == ETH_RX_EMPTY)
                return;
            if (frame.outcome == ETH_RX_FRAME) {
                struct rx_reader reader = { g->env.eth, &slot, false };

                g->ops->input_rx(g->ops->ctx, frame.length, frame.ethertype, rx_read_cb, rx_release_cb, &reader);
                rx_release_cb(&reader);     /* a frame the stack dropped without releasing it */
            }
        } else if (g->env.rx_buf != NULL && g->env.rx_buf_cap != 0) {
            if (eth_rx_poll(g->env.eth, g->env.rx_buf, g->env.rx_buf_cap, &frame) != ETH_OK || frame.outcome == ETH_RX_EMPTY)
                return;
            if (frame.outcome == ETH_RX_FRAME)
                g->ops->input(g->ops->ctx, g->env.rx_buf, frame.length, frame.ethertype);
        } else {
            return;
        }
    }
}

static bool net_udp_open(void *ctx, enum platform_socket s, uint16_t port, uint8_t tos)
{
    const struct net_glue *g = self(ctx);

    return have_stack(g) && g->ops->udp_open(g->ops->ctx, s, port, tos);
}

static void net_udp_close(void *ctx, enum platform_socket s)
{
    const struct net_glue *g = self(ctx);

    if (have_stack(g))
        g->ops->udp_close(g->ops->ctx, s);
}

static bool net_udp_send(void *ctx, enum platform_socket s, const uint8_t ip[4], uint16_t port, const uint8_t *data, size_t len)
{
    const struct net_glue *g = self(ctx);

    return have_stack(g) && g->ops->udp_send(g->ops->ctx, s, ip, port, data, len);
}

static bool net_udp_broadcast(void *ctx, enum platform_socket s, const uint8_t *data, size_t len, uint16_t port)
{
    const struct net_glue *g = self(ctx);

    return have_stack(g) && g->ops->udp_broadcast(g->ops->ctx, s, data, len, port);
}

static void net_dns_request(void *ctx, const char *host)
{
    const struct net_glue *g = self(ctx);

    if (have_stack(g))
        g->ops->dns_request(g->ops->ctx, host);
}

static bool net_dns_result(void *ctx, uint8_t ip[4])
{
    const struct net_glue *g = self(ctx);

    return have_stack(g) && g->ops->dns_result(g->ops->ctx, ip);
}

/* ---- TCP: forwarded to the stack; without one nothing can be opened ---- */

static void net_tcp_set_events(void *ctx, const struct platform_tcp_events *events)
{
    const struct net_glue *g = self(ctx);

    if (have_stack(g))
        g->ops->tcp_set_events(g->ops->ctx, events);
}

static int net_tcp_new(void *ctx)
{
    const struct net_glue *g = self(ctx);

    return have_stack(g) ? g->ops->tcp_new(g->ops->ctx) : -1;
}

static int net_tcp_bind_listen(void *ctx, int pcb, uint16_t port)
{
    const struct net_glue *g = self(ctx);

    return have_stack(g) ? g->ops->tcp_bind_listen(g->ops->ctx, pcb, port) : -1;
}

static int net_tcp_connect(void *ctx, int pcb, const uint8_t ip[4], uint16_t port)
{
    const struct net_glue *g = self(ctx);

    return have_stack(g) ? g->ops->tcp_connect(g->ops->ctx, pcb, ip, port) : -1;
}

static int net_tcp_write(void *ctx, int pcb, const uint8_t *data, size_t len)
{
    const struct net_glue *g = self(ctx);

    return have_stack(g) ? g->ops->tcp_write(g->ops->ctx, pcb, data, len) : -1;
}

static void net_tcp_output(void *ctx, int pcb)
{
    const struct net_glue *g = self(ctx);

    if (have_stack(g))
        g->ops->tcp_output(g->ops->ctx, pcb);
}

static int net_tcp_close(void *ctx, int pcb)
{
    const struct net_glue *g = self(ctx);

    return have_stack(g) ? g->ops->tcp_close(g->ops->ctx, pcb) : 0;
}

static void net_tcp_abort(void *ctx, int pcb)
{
    const struct net_glue *g = self(ctx);

    if (have_stack(g))
        g->ops->tcp_abort(g->ops->ctx, pcb);
}

static size_t net_tcp_send_space(void *ctx, int pcb)
{
    const struct net_glue *g = self(ctx);

    return have_stack(g) ? g->ops->tcp_send_space(g->ops->ctx, pcb) : 0;
}

static bool net_lease(void *ctx, struct platform_net_lease *out)
{
    const struct net_glue *g = self(ctx);

    return have_stack(g) && g->ops->lease != NULL && g->ops->lease(g->ops->ctx, out);
}

static bool net_dns_idle(void *ctx)
{
    const struct net_glue *g = self(ctx);

    return !have_stack(g) || g->ops->dns_idle == NULL || g->ops->dns_idle(g->ops->ctx);
}

static bool net_dns_lookup(void *ctx, const char *host, uint8_t ip[4])
{
    const struct net_glue *g = self(ctx);

    return have_stack(g) && g->ops->dns_lookup != NULL && g->ops->dns_lookup(g->ops->ctx, host, ip);
}

void net_glue_init(struct net_glue *g, const struct net_glue_env *env, const struct net_stack_ops *ops)
{
    memset(g, 0, sizeof *g);
    g->env = *env;
    g->ops = ops;
}

void net_glue_fill(struct net_glue *g, struct platform_net_hal *hal)
{
    hal->ctx = g;
    hal->stack_init = net_stack_init;
    hal->ref_clock_running = net_ref_clock_running;
    hal->netif_configure = net_netif_configure;
    hal->link_up = net_link_up;
    hal->local_address = net_local_address;
    hal->poll = net_poll;
    hal->udp_open = net_udp_open;
    hal->udp_close = net_udp_close;
    hal->udp_send = net_udp_send;
    hal->udp_broadcast = net_udp_broadcast;
    hal->dns_request = net_dns_request;
    hal->dns_result = net_dns_result;
    hal->tcp_set_events = net_tcp_set_events;
    hal->tcp_new = net_tcp_new;
    hal->tcp_bind_listen = net_tcp_bind_listen;
    hal->tcp_connect = net_tcp_connect;
    hal->tcp_write = net_tcp_write;
    hal->tcp_output = net_tcp_output;
    hal->tcp_close = net_tcp_close;
    hal->tcp_abort = net_tcp_abort;
    hal->tcp_send_space = net_tcp_send_space;
    hal->lease = net_lease;
    hal->dns_idle = net_dns_idle;
    hal->dns_lookup = net_dns_lookup;
}

void net_glue_tick_1s(struct net_glue *g)
{
    bool up;

    if (!have_stack(g) || g->env.eth_running == NULL || !*g->env.eth_running)
        return;
    (void)eth_link_poll(g->env.eth);
    up = g->env.eth->link_up;
    if (up != g->link_reported) {
        g->link_reported = up;
        g->ops->link_changed(g->ops->ctx, up);
    }
}

void net_glue_tick_100ms(struct net_glue *g)
{
    if (!have_stack(g) || stack_busy(g))
        return;
    if (g->dhcp_pending && wired_up(g)) {
        g->dhcp_pending = false;
        g->ops->start_dhcp(g->ops->ctx);
    }
    g->ops->tick_100ms(g->ops->ctx);
}

bool net_glue_transmit(struct net_glue *g, const uint8_t *frame, size_t len)
{
    bool queued = false;

    if (!wired_up(g))
        return true;
    (void)eth_tx_frame(g->env.eth, frame, len, &queued);
    return true;
}

bool net_glue_tx_begin(struct net_glue *g, size_t len, struct eth_tx_slot *slot)
{
    bool ready = false;

    if (!wired_up(g))
        return false;
    return eth_tx_begin(g->env.eth, len, slot, &ready) == ETH_OK && ready;
}

void net_glue_tx_write(struct net_glue *g, struct eth_tx_slot *slot, const uint8_t *data, size_t len)
{
    (void)eth_tx_write(g->env.eth, slot, data, len);
}

void net_glue_tx_commit(struct net_glue *g, const struct eth_tx_slot *slot)
{
    (void)eth_tx_commit(g->env.eth, slot);
}

void net_glue_udp_rx(struct net_glue *g, enum platform_socket socket, const uint8_t src_ip[4], uint16_t src_port, const uint8_t *data, size_t len)
{
    g->env.deliver(g->env.ctx, socket, src_ip, src_port, data, len);
}
