/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Interface of the TCP/IP stack as the application sees it.
 * The stack (lwIP) is a library and is not part of this tree: the integrator fills this table over lwIP's raw API.
 * Every member must be non-NULL. All calls come from the main loop, never from an interrupt. */
#ifndef RRC_NET_NET_STACK_H
#define RRC_NET_NET_STACK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hal/platform_hal.h"
#include "net/ethernet_phy.h"

struct net_stack_ops {
    void *ctx;
    /* Initialise the stack and add the interface (MAC, link-level output = net_glue_transmit). false: stack unusable. */
    bool (*init)(void *ctx, const struct platform_net_params *params);
    /* Static address and mask/gateway/DNS, or prepare DHCP (started later by start_dhcp). */
    void (*configure)(void *ctx, const struct platform_net_params *params);
    void (*start_dhcp)(void *ctx);
    /* One received Ethernet frame (CRC stripped, no pad), already classified by EtherType. */
    void (*input)(void *ctx, const uint8_t *frame, size_t len, enum eth_ethertype_class kind);
    /* The EMAC link went up/down (netif_set_link_up / down). */
    void (*link_changed)(void *ctx, bool up);
    bool (*netif_up)(void *ctx);                       /* interface administratively up */
    bool (*address)(void *ctx, uint8_t ip[4]);         /* the interface's IPv4 address, false while it has none */
    void (*tick_100ms)(void *ctx);                     /* the stack's periodic work */
    /* true while the stack runs a TCP callback. lwIP keeps the segment being processed in globals, so another frame or a timer
     * must not reach it then; net_glue skips both. NULL: never busy. UDP callbacks may nest (sip_settle_wait does). */
    bool (*busy)(void *ctx);

    bool (*udp_open)(void *ctx, enum platform_socket s, uint16_t local_port, uint8_t tos);
    void (*udp_close)(void *ctx, enum platform_socket s);
    bool (*udp_send)(void *ctx, enum platform_socket s, const uint8_t ip[4], uint16_t port, const uint8_t *data, size_t len);
    bool (*udp_broadcast)(void *ctx, enum platform_socket s, const uint8_t *data, size_t len, uint16_t port);
    void (*dns_request)(void *ctx, const char *host);
    bool (*dns_result)(void *ctx, uint8_t ip[4]);

    /* TCP: same contract as the members of the same name in `struct platform_net_hal` (net_glue forwards them one to one). */
    void (*tcp_set_events)(void *ctx, const struct platform_tcp_events *events);
    int (*tcp_new)(void *ctx);
    int (*tcp_bind_listen)(void *ctx, int pcb, uint16_t port);
    int (*tcp_connect)(void *ctx, int pcb, const uint8_t ip[4], uint16_t port);
    int (*tcp_write)(void *ctx, int pcb, const uint8_t *data, size_t len);
    void (*tcp_output)(void *ctx, int pcb);
    int (*tcp_close)(void *ctx, int pcb);
    void (*tcp_abort)(void *ctx, int pcb);
    size_t (*tcp_send_space)(void *ctx, int pcb);

    /* Mask, gateway and DNS server the interface uses; false while there is no interface. Optional (NULL: unknown). */
    bool (*lease)(void *ctx, struct platform_net_lease *out);
    /* Multi-host DNS state. Optional (NULL: unknown). */
    bool (*dns_idle)(void *ctx);
    bool (*dns_lookup)(void *ctx, const char *host, uint8_t ip[4]);
    /* Optional streaming frame input: reads directly from the EMAC RX slot without a caller frame buffer. When the frame is
     * copied (or dropped) it calls `release` before it hands anything to the stack: the EMAC input advances
     * RxConsumeIndex before etharp/ip_input, so a network poll nested in a callback (a DNS wait, telnet back-pressure) starts
     * at the next frame. `release` may be called more than once; only the first call counts. */
    void (*input_rx)(void *ctx, size_t len, enum eth_ethertype_class kind,
                     void (*read)(void *read_ctx, size_t offset, uint8_t *dst, size_t n),
                     void (*release)(void *read_ctx), void *read_ctx);
};

#endif
