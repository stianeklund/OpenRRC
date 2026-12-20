/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Application wiring of the SNTP client: the UDP socket PLATFORM_SOCKET_SNTP, the real-time clock of the platform and the
 * 1 s scheduler slot. */
#ifndef RRC_APP_APP_SNTP_H
#define RRC_APP_APP_SNTP_H

#include <stddef.h>
#include <stdint.h>

#include "hal/platform_hal.h"
#include "net/sntp.h"
#include "util/log_line.h"

struct app_sntp {
    struct sntp client;
    const struct platform_net_hal *net;
    const struct platform_system_hal *sys;
    log_fn log;          /* the app's log sink, set after init; may be NULL */
    void *log_ctx;
};

/* Both HAL tables must outlive `t`. Nothing is opened before the first request. */
void app_sntp_init(struct app_sntp *t, const struct platform_net_hal *net, const struct platform_system_hal *sys);

/* Boot step 20: see sntp_configure. */
void app_sntp_configure(struct app_sntp *t, const uint8_t server[4], int8_t zone_hours, uint32_t first_delay_s, uint32_t period_s);

/* 1 s group, slot 3. */
void app_sntp_tick(struct app_sntp *t);

/* Console sys menu '4': one request to `server` now. */
void app_sntp_request(struct app_sntp *t, const uint8_t server[4]);

/* Datagram of PLATFORM_SOCKET_SNTP. */
void app_sntp_receive(struct app_sntp *t, const uint8_t src_ip[4], const uint8_t *data, size_t len);

#endif
