/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Application wiring of the STUN service.
 * Owns the STUN client and the three-port endpoint test and maps them onto the platform network interface:
 *   app_stun_start()    1 s link-start slot, once per link-up
 *   app_stun_tick()     100 ms group, step 5
 *   app_stun_receive()  datagram of PLATFORM_SOCKET_STUN
 *   app_stun_complete() gate of the radio mode state machines */
#ifndef RRC_APP_APP_STUN_H
#define RRC_APP_APP_STUN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "hal/platform_hal.h"
#include "net/stun.h"
#include "util/log_line.h"

struct app_stun {
    struct stun_client client;
    struct stun_endpoints endpoints;
    const struct platform_net_hal *net;
    const struct platform_system_hal *sys;
    log_fn log;          /* the app's log sink, set after init; may be NULL */
    void *log_ctx;
    const uint32_t *tick_counter;   /* free-running 1 ms counter: the transaction id source */
};

/* `tick_counter` must outlive `s`. Nothing is queued until app_stun_start(). */
void app_stun_init(struct app_stun *s, const struct platform_net_hal *net, const struct platform_system_hal *sys,
                   const uint32_t *tick_counter, uint8_t debug_level);

/* Queue one NAT test per local port, in the order SIP, audio, command. An empty `server` marks the service
 * finished at once. The completion bits are not cleared on a repeated start. */
void app_stun_start(struct app_stun *s, const char *server, uint16_t sip_port, uint16_t audio_port,
                    uint16_t cmd_port);

void app_stun_tick(struct app_stun *s);
void app_stun_receive(struct app_stun *s, const uint8_t *data, size_t len);
bool app_stun_complete(const struct app_stun *s);

/* Latest result for the status page: the NAT type and the external ports the tests found. The ports are 0
 * until a test of that port finished. */
struct app_stun_result {
    uint8_t nat_type;              /* enum stun_nat_type */
    uint16_t sip_port, audio_port, cmd_port;
};

struct app_stun_result app_stun_result(const struct app_stun *s);

#endif
