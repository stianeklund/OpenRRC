/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Application wiring of the console UDP tools: the sys menu keys 'a' (send test datagrams) and 'b' (listen and print) over
 * two platform sockets, PLATFORM_SOCKET_UDP_TEST_RECEIVE and PLATFORM_SOCKET_UDP_TEST_SEND. */
#ifndef RRC_APP_APP_UDP_TEST_H
#define RRC_APP_APP_UDP_TEST_H

#include <stddef.h>
#include <stdint.h>

#include "hal/platform_hal.h"
#include "net/udp_cmd.h"
#include "util/log_line.h"

struct app_udp_test {
    struct udp_cmd cmd;
    const struct platform_net_hal *net;
    const struct platform_system_hal *sys;
    log_fn log;          /* the app's log sink, set after init; may be NULL */
    void *log_ctx;
};

/* Both HAL tables must outlive `t`. Nothing is opened before the first command. */
void app_udp_test_init(struct app_udp_test *t, const struct platform_net_hal *net, const struct platform_system_hal *sys);

/* Datagram of PLATFORM_SOCKET_UDP_TEST_RECEIVE. */
void app_udp_test_receive(struct app_udp_test *t, const uint8_t *data, size_t len, uint16_t src_port);

#endif
