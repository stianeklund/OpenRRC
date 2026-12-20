/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Network glue of the application: moves EMAC frames between `struct eth_phy` and the TCP/IP stack and implements
 * `struct platform_net_hal`. No hardware access, no lwIP symbols. */
#ifndef RRC_NET_NET_GLUE_H
#define RRC_NET_NET_GLUE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hal/platform_hal.h"
#include "net/ethernet_phy.h"
#include "net/net_stack.h"

enum { NET_GLUE_FRAME_MAX = ETH_BUFFER_SIZE, NET_GLUE_RX_BURST = ETH_RING_SIZE };

struct net_glue_env {
    struct eth_phy *eth;
    const bool *eth_running;                        /* app->eth_running */
    /* A datagram for the application (app_udp_rx). */
    void (*deliver)(void *ctx, enum platform_socket socket, const uint8_t src_ip[4], uint16_t src_port, const uint8_t *data, size_t len);
    bool (*ref_clock_running)(void *ctx);           /* the board's ENET_REF_CLK check */
    void *ctx;                                      /* for the callbacks above */
    uint8_t *rx_buf;                                /* scratch buffer for `ops->input`; NULL when `ops->input_rx` streams directly */
    size_t rx_buf_cap;
};

struct net_glue {
    struct net_glue_env env;
    const struct net_stack_ops *ops;                /* NULL: no stack linked */
    bool dhcp_pending;
    bool link_reported;
};

void net_glue_init(struct net_glue *g, const struct net_glue_env *env, const struct net_stack_ops *ops);

/* The platform interface, ctx = the net_glue. */
void net_glue_fill(struct net_glue *g, struct platform_net_hal *hal);

/* 1 s service of the wired link: eth_link_poll and the stack's link edge. */
void net_glue_tick_1s(struct net_glue *g);
/* 100 ms service: DHCP start once the link is up, then the stack's timers. */
void net_glue_tick_100ms(struct net_glue *g);

/* For the stack: link-level output. Returns true also when the frame was dropped (ring full or link down). */
bool net_glue_transmit(struct net_glue *g, const uint8_t *frame, size_t len);
/* Streaming link-level output directly into an EMAC TX descriptor buffer. */
bool net_glue_tx_begin(struct net_glue *g, size_t len, struct eth_tx_slot *slot);
void net_glue_tx_write(struct net_glue *g, struct eth_tx_slot *slot, const uint8_t *data, size_t len);
void net_glue_tx_commit(struct net_glue *g, const struct eth_tx_slot *slot);
/* For the stack: a datagram arrived on one of the application's sockets. */
void net_glue_udp_rx(struct net_glue *g, enum platform_socket socket, const uint8_t src_ip[4], uint16_t src_port, const uint8_t *data, size_t len);

#endif
