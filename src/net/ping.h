/* SPDX-License-Identifier: GPL-3.0-or-later */
/* ICMP echo watchdog of the RRC-1258.
 *
 * Once per second `ping_tick()` counts down; every `interval` seconds it sends one echo request
 * to a fixed address. A reply (matched by identifier and sequence) clears the failure count; a
 * missing reply increments it, and in mode PING_REBOOT a unit that missed `fail_limit` replies in
 * a row restarts itself. Raw ICMP I/O is reached through struct ping_hal. */
#ifndef RRC_NET_PING_H
#define RRC_NET_PING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "util/log_line.h"

enum {
    PING_PACKET_LEN = 40,             /* ICMP header 8 + 32 payload bytes */
    PING_PAYLOAD_LEN = 32,
    PING_ICMP_ECHO_REQUEST = 8,
    PING_ICMP_ECHO_REPLY = 0,
    PING_IDENTIFIER = 0xafaf,
    PING_MIN_START_DELAY_S = 10,
    PING_REPLY_WAIT_S = 2,            /* seconds after a send during which a missing reply is not yet a failure */
    PING_NO_REPLY = 0xffff,           /* round trip value while nothing was received */
    PING_RESET_DELAY_MS = 1000,
    PING_RESET_REASON = 6,            /* system_reset_delay code */
    PING_LOG_MAX = 80,
    PING_IP_HEADER_MIN = 20
};

/* Enable argument: 0 off, 1 count failures, 2 count and reboot after fail_limit failures.
 * PING_QUERY reads the current mode instead of setting it. */
enum ping_mode { PING_OFF = 0, PING_COUNT = 1, PING_REBOOT = 2, PING_QUERY = 0xff };

/* What the status page shows. */
enum ping_state { PING_STATE_OFF = 0, PING_STATE_WAITING = 1, PING_STATE_OK = 2, PING_STATE_FAILING = 3 };

struct ping_hal {
    void *ctx;
    /* Create the raw ICMP endpoint bound to any address. Called once, from ping_configure. */
    bool (*open)(void *ctx);
    /* Send `len` bytes (an ICMP message without IP header) to `ip`. */
    bool (*send)(void *ctx, const uint8_t ip[4], const uint8_t *icmp, size_t len);
    uint32_t (*now_ms)(void *ctx);                                  /* free running 1 ms counter */
    void (*reset_delayed)(void *ctx, uint32_t delay_ms, uint8_t reason);
    log_fn log;                       /* may be NULL */
};

struct ping {
    struct ping_hal hal;
    bool opened;
    uint8_t target[4];
    uint16_t interval_s;
    uint16_t countdown_s;         /* seconds to the next echo request */
    uint8_t fail_limit;
    uint8_t mode;                 /* enum ping_mode */
    uint8_t failures;             /* saturates at 255 */
    bool awaiting;                /* an echo request is outstanding */
    bool replied;
    uint16_t sequence;
    uint16_t round_trip_ms;       /* PING_NO_REPLY when none */
    uint32_t sent_ms;
};

void ping_init(struct ping *p, const struct ping_hal *hal);

/* A target whose first octet is 0 is refused. A zero interval becomes 1 second,
 * a start delay below 10 becomes 10 seconds. Opens the raw endpoint on the first valid call. */
void ping_configure(struct ping *p, const uint8_t ip[4], uint16_t interval_s, uint16_t start_delay_s,
                    uint8_t fail_limit);

/* Set the mode (PING_OFF/COUNT/REBOOT), or return it for PING_QUERY. A mode
 * request without an open endpoint selects PING_OFF. */
uint8_t ping_enable(struct ping *p, uint8_t mode);

/* Once per second. */
void ping_tick(struct ping *p);

/* `packet` is an IPv4 datagram handed over by the raw endpoint, `src` its source.
 * Returns true if it was the reply to the outstanding request. The caller keeps the buffer. */
bool ping_receive(struct ping *p, const uint8_t *packet, size_t len, const uint8_t src[4]);

enum ping_state ping_state(const struct ping *p);
uint16_t ping_round_trip_ms(const struct ping *p);

/* RFC 1071 checksum of `len` bytes, as the 16-bit value that goes into the header. */
uint16_t ping_checksum(const uint8_t *data, size_t len);

#endif
