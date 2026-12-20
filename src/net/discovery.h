/* SPDX-License-Identifier: GPL-3.0-or-later */
/* UDP discovery / config responder on port 12999. The network, the settings store and the reboot are HAL callbacks. */
#ifndef RRC_DISCOVERY_H
#define RRC_DISCOVERY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    DISCOVERY_PORT = 12999,
    DISCOVERY_RX_MAX = 512,            /* larger datagrams are dropped */
    DISCOVERY_REPLY_MAX = 200,         /* firmware pbuf size */
    DISCOVERY_REBOOT_DELAY_MS = 500,
    DISCOVERY_REBOOT_REASON = 0x11
};

/* The part of the unit's settings the protocol reads and writes. */
struct discovery_settings {
    uint32_t serial;
    uint8_t ip[4];
    uint8_t netmask[4];
    uint8_t gateway[4];
    uint8_t dns[4];
    uint8_t dhcp;              /* 0 or 1 */
    uint16_t web_port;
    bool control_panel;        /* reported as "Control" instead of "Radio" */
};

struct discovery_hal {
    void *ctx;
    /* Send `len` bytes to 255.255.255.255:`dst_port` from the discovery socket. */
    bool (*send_broadcast)(void *ctx, const uint8_t *data, size_t len, uint16_t dst_port);
    /* Persist the new settings. Returning false aborts the change. */
    bool (*store_settings)(void *ctx, const struct discovery_settings *settings);
    /* Reset the unit after `delay_ms`; `reason` goes to the reset-reason register. */
    void (*reboot)(void *ctx, uint32_t delay_ms, uint8_t reason);
};

struct discovery {
    struct discovery_settings settings;   /* live copy; updated by an accepted Config */
    const char *fw_version;               /* "2.95" */
    bool allow_config;                    /* false after init: Config requests are ignored */
    struct discovery_hal hal;
};

enum discovery_result {
    DISCOVERY_IGNORED,          /* not for us / malformed / denied: no reply */
    DISCOVERY_SCAN_ANSWERED,    /* ScanAck sent */
    DISCOVERY_CONFIG_APPLIED,   /* ConfAck sent, reboot requested */
    DISCOVERY_CONFIG_REFUSED    /* ConfNack sent */
};

/* Config requests stay disabled until the caller sets d->allow_config. */
void discovery_init(struct discovery *d, const struct discovery_settings *settings,
                    const char *fw_version, const struct discovery_hal *hal);

/* Handle one received datagram (`src_port` is where the reply goes). */
enum discovery_result discovery_receive(struct discovery *d, const uint8_t *data, size_t len,
                                        uint16_t src_port);

#endif
