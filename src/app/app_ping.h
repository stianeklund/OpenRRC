/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Application wiring of the ping watchdog: the raw ICMP endpoint PLATFORM_SOCKET_PING, the 1 ms counter as the
 * round-trip clock, the delayed reset and the 1 s scheduler slot. */
#ifndef RRC_APP_APP_PING_H
#define RRC_APP_APP_PING_H

#include <stddef.h>
#include <stdint.h>

#include "hal/platform_hal.h"
#include "net/ping.h"
#include "util/log_line.h"

struct app_ping {
    struct ping client;
    const struct platform_net_hal *net;
    const struct platform_system_hal *sys;
    log_fn log;          /* the app's log sink, set after init; may be NULL */
    void *log_ctx;
    const uint32_t *tick_counter;   /* free-running 1 ms counter */
};

/* Both HAL tables and `tick_counter` must outlive `t`. The endpoint is created by the first app_ping_configure. */
void app_ping_init(struct app_ping *t, const struct platform_net_hal *net, const struct platform_system_hal *sys, const uint32_t *tick_counter);

/* Boot step 22: configure and set the mode (enum ping_mode). */
void app_ping_start(struct app_ping *t, const uint8_t ip[4], uint16_t interval_s, uint16_t start_delay_s, uint8_t fail_limit, uint8_t mode);

/* 1 s group, slot 12. */
void app_ping_tick(struct app_ping *t);

/* Datagram of PLATFORM_SOCKET_PING: a whole IPv4 packet. */
void app_ping_receive(struct app_ping *t, const uint8_t src_ip[4], const uint8_t *packet, size_t len);

#endif
