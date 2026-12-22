/* SPDX-License-Identifier: GPL-3.0-or-later */
/* TCP part of the lwIP 1.2.x adapter. */
#ifndef RRC_PORT_LWIP_TCP_H
#define RRC_PORT_LWIP_TCP_H

#include "net/net_stack.h"

/* Forgets every connection (the stack was just re-initialised) and fills the tcp_* members of `ops`. lwIP is a singleton, so is this. */
void port_lwip_tcp_fill(struct net_stack_ops *ops);

/* true while lwIP runs one of the TCP callbacks (net_stack_ops.busy). */
bool port_lwip_tcp_busy(void);

#ifdef PORT_LWIP_MEMSTATS
/* Measurement builds only (build.sh LWIP_MEMSTATS=1): open connections lwIP aborted since boot. */
uint32_t port_lwip_tcp_aborts(void);
#endif

#endif
