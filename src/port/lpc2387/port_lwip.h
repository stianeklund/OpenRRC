/* SPDX-License-Identifier: GPL-3.0-or-later */
/* lwIP 1.2.x raw-API adapter: fills `struct net_stack_ops`.
 * lwIP is a library and is compiled from upstream sources; this file only calls its public raw API. */
#ifndef RRC_PORT_LWIP_H
#define RRC_PORT_LWIP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "net/net_stack.h"
#include "util/log_line.h"

struct port_lwip_env {
    void *ctx;
    /* Streaming link-level output of one Ethernet frame (no pad, no CRC). `tx_begin` returns false when the frame is dropped. */
    bool (*tx_begin)(void *ctx, size_t len);
    void (*tx_write)(void *ctx, const uint8_t *data, size_t len);
    void (*tx_commit)(void *ctx);
    /* A datagram for the application (port_net_udp_rx). */
    void (*deliver)(void *ctx, enum platform_socket socket, const uint8_t src_ip[4], uint16_t src_port, const uint8_t *data, size_t len);
    /* Optional console log line for DNS diagnostics. */
    log_fn log;
};

/* Resets the adapter (single instance: lwIP itself is a singleton) and returns its ops table. NULL when no lwIP is linked
 * (port_lwip_absent.c): the application then keeps answering "not available". */
const struct net_stack_ops *port_lwip_ops(const struct port_lwip_env *env);

/* DNS status of the web page: `poll` once a minute and on every link-up edge, `text` writes the status line. */
/* The resolver tick, 100 ms scheduler slot 4 (after the session poll and the mode callback of slots 2 and 3). */
void port_lwip_dns_tick(void);
void port_lwip_set_debug_level(uint8_t level);
void port_lwip_dns_status_poll(bool server_configured, const char *contact);
size_t port_lwip_dns_status_text(bool server_configured, const char *contact, char *out, size_t cap);

/* For the sys menu memory map: allocates 1, 51, 101, ... bytes from the lwIP heap, freeing each block, until one fails, and
 * returns the last size that worked (1 when none did). 0 in an image without lwIP. */
uint32_t port_lwip_heap_max_block(void);

#ifdef PORT_LWIP_MEMSTATS
/* Measurement builds only (build.sh LWIP_MEMSTATS=1): writes the lwIP high-water lines (system_info_net_memory) and returns their
 * length. The normal images do not have it. */
size_t port_lwip_net_memory_report(char *out, size_t cap);
#endif

#endif
