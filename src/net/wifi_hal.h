/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef RRC_WIFI_HAL_H
#define RRC_WIFI_HAL_H
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "util/log_line.h"

/* Hardware abstraction for the SPI-attached Wi-Fi module.  Every call receives
 * `ctx`.  One chip_select(true)..chip_select(false) pair delimits one SPI frame;
 * the module treats each frame separately. */
struct wifi_hal {
    void *ctx;
    /* Full-duplex byte exchange of `len` bytes while chip select is asserted.
     * tx == NULL clocks out zeros; rx == NULL discards the received bytes. */
    void (*spi_transfer)(void *ctx, const uint8_t *tx, uint8_t *rx, size_t len);
    void (*chip_select)(void *ctx, bool asserted);
    /* true drives the module reset/enable line to its active level. */
    void (*reset_line)(void *ctx, bool asserted);
    /* true masks the USB interrupt (it must not preempt an SPI frame); false restores it. */
    void (*bus_lock)(void *ctx, bool locked);
    void (*delay_ms)(void *ctx, uint32_t ms);
    uint32_t (*now_ms)(void *ctx);
    /* Called inside wait loops so background work keeps running. May be a no-op. */
    void (*yield)(void *ctx);
    /* Delivers one received Ethernet frame (no lwIP pad bytes); valid only during the call. */
    void (*rx_frame)(void *ctx, const uint8_t *frame, size_t len);
    /* Optional (NULL: silent). Bring-up console lines, each with its own line end. */
    log_fn log;
};
#endif
