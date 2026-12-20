/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "wifi_spi.h"

static void frame(const struct wifi_hal *hal, const uint8_t *tx, uint8_t *rx, size_t len)
{
    hal->bus_lock(hal->ctx, true);
    hal->chip_select(hal->ctx, true);
    hal->spi_transfer(hal->ctx, tx, rx, len);
    hal->chip_select(hal->ctx, false);
    hal->bus_lock(hal->ctx, false);
}

static uint32_t elapsed_since(const struct wifi_hal *hal, uint32_t t0)
{
    return hal->now_ms(hal->ctx) - t0;
}

size_t wifi_spi_pad4(size_t len)
{
    return (len + 3u) & ~(size_t)3u;
}

int wifi_spi_ping(const struct wifi_hal *hal)
{
    const uint8_t tx[2] = {WIFI_OP_PING, 0};
    uint32_t t0 = hal->now_ms(hal->ctx);
    do {
        uint8_t rx[2] = {0, 0};
        frame(hal, tx, rx, sizeof tx);
        if (rx[1] == WIFI_REPLY_ACK) return WIFI_OK;
        hal->delay_ms(hal->ctx, 20);
    } while (elapsed_since(hal, t0) <= WIFI_PING_MS);
    return WIFI_ERR_TIMEOUT;
}

int wifi_spi_handshake(const struct wifi_hal *hal, uint8_t op, uint8_t arg)
{
    uint32_t t0 = hal->now_ms(hal->ctx);
    do {
        uint8_t rx = 0;
        frame(hal, &op, NULL, 1);
        frame(hal, &arg, &rx, 1);
        if (rx == WIFI_REPLY_ACK) return WIFI_OK;
        if (rx == WIFI_REPLY_REJECT) return WIFI_ERR_REJECTED;
    } while (elapsed_since(hal, t0) <= WIFI_HANDSHAKE_MS);
    return WIFI_ERR_TIMEOUT;
}

int wifi_spi_wait_ready(const struct wifi_hal *hal, uint32_t timeout_ms)
{
    uint32_t t0 = hal->now_ms(hal->ctx);
    do {
        uint8_t rx = 0;
        frame(hal, NULL, &rx, 1);
        if (rx == WIFI_REPLY_READY) return WIFI_OK;
    } while (elapsed_since(hal, t0) <= timeout_ms);
    return WIFI_ERR_TIMEOUT;
}

static void send_length(const struct wifi_hal *hal, size_t len)
{
    const uint8_t tx[2] = {(uint8_t)(len & 0xffu), (uint8_t)((len >> 8) & 0xffu)};
    frame(hal, tx, NULL, sizeof tx);
}

int wifi_spi_write_block(const struct wifi_hal *hal, uint8_t channel, const uint8_t *data, size_t len)
{
    if ((!data && len) || len > 0xffffu) return WIFI_ERR_ARG;
    int rc = wifi_spi_handshake(hal, WIFI_OP_WRITE_BLOCK, channel);
    if (rc != WIFI_OK) return rc;
    send_length(hal, len);
    if (len) frame(hal, data, NULL, len);
    return WIFI_OK;
}

int wifi_spi_read_block(const struct wifi_hal *hal, uint8_t *out, size_t len)
{
    if ((!out && len) || len > 0xffffu) return WIFI_ERR_ARG;
    int rc = wifi_spi_handshake(hal, WIFI_OP_READ_BLOCK, 0);
    if (rc != WIFI_OK) return rc;
    send_length(hal, len);
    rc = wifi_spi_wait_ready(hal, WIFI_READY_MS);
    if (rc != WIFI_OK) return rc;
    if (len) frame(hal, NULL, out, len);
    return WIFI_OK;
}

int wifi_spi_write_mem(const struct wifi_hal *hal, uint32_t address, const uint8_t *data, size_t len)
{
    if ((!data && len) || len > 0xffffu) return WIFI_ERR_ARG;
    int rc = wifi_spi_handshake(hal, WIFI_OP_WRITE_MEM, 0);
    if (rc != WIFI_OK) return rc;
    send_length(hal, len);
    const uint8_t addr[4] = {(uint8_t)address, (uint8_t)(address >> 8), (uint8_t)(address >> 16),
                             (uint8_t)(address >> 24)};
    frame(hal, addr, NULL, sizeof addr);
    if (len) frame(hal, data, NULL, len);
    return WIFI_OK;
}

int wifi_spi_read_status(const struct wifi_hal *hal, uint8_t *status)
{
    int rc = wifi_spi_handshake(hal, WIFI_OP_READ_STATUS, 0);
    if (rc != WIFI_OK) return rc;
    rc = wifi_spi_wait_ready(hal, WIFI_READY_MS);
    if (rc != WIFI_OK) return rc;
    frame(hal, NULL, status, 1);
    return WIFI_OK;
}
