/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Network glue on the LPC2387: EMAC frame path, ENET_REF_CLK check, and the entry points for a linked TCP/IP stack. */
#ifndef RRC_PORT_NET_H
#define RRC_PORT_NET_H

#include "app/app_main.h"
#include "net/net_stack.h"

/* Fills platform_net_hal. The lwIP adapter (port_lwip.c) is installed here; images built without the lwIP sources use port_lwip_absent.c and every socket call answers "not available". */
void port_net_fill(struct platform_net_hal *hal, struct app *app);

/* Replaces the stack ops (tests, alternative stacks). Call before app_init() boots; the ops table must outlive the application. */
void port_net_set_stack(const struct net_stack_ops *ops);

/* For the stack adapter: link-level output (true even when dropped) and the receive path of datagrams. */
bool port_net_transmit(const uint8_t *frame, size_t len);
void port_net_udp_rx(enum platform_socket socket, const uint8_t src_ip[4], uint16_t src_port, const uint8_t *data, size_t len);

/* Services APP_SERVICE_NET_100MS and APP_SERVICE_NET_1S. */
void port_net_tick_100ms(void);
void port_net_tick_1s(void);

#endif
