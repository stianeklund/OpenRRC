/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef RRC_WIFI_SPI_H
#define RRC_WIFI_SPI_H
#include "wifi_hal.h"

enum {
    WIFI_OK = 0,
    WIFI_ERR_TIMEOUT = -1,
    WIFI_ERR_REJECTED = -2,
    WIFI_ERR_BUSY = -3,
    WIFI_ERR_ARG = -4,
    WIFI_ERR_PROTOCOL = -5
};

/* First byte of a handshake frame. */
enum wifi_spi_op {
    WIFI_OP_PING = 0x15,
    WIFI_OP_READ_STATUS = 0x41,
    WIFI_OP_READ_MEM = 0x54,
    WIFI_OP_READ_BLOCK = 0x5c,
    WIFI_OP_WRITE_MEM = 0x74,
    WIFI_OP_WRITE_BLOCK = 0x7c
};
/* Second handshake byte of block transfers. */
enum { WIFI_CHANNEL_FRAME = 2, WIFI_CHANNEL_CONTROL = 4 };
/* Bytes the module returns. */
enum { WIFI_REPLY_ACK = 'X', WIFI_REPLY_REJECT = 'R', WIFI_REPLY_READY = 'U' };
enum { WIFI_HANDSHAKE_MS = 1000, WIFI_READY_MS = 10000, WIFI_PING_MS = 10, WIFI_HEADER_LEN = 16 };

/* All lengths are in bytes; block lengths are normally a multiple of 4 (see wifi_spi_pad4). */
size_t wifi_spi_pad4(size_t len);
int wifi_spi_ping(const struct wifi_hal *hal);
int wifi_spi_handshake(const struct wifi_hal *hal, uint8_t op, uint8_t arg);
int wifi_spi_wait_ready(const struct wifi_hal *hal, uint32_t timeout_ms);
int wifi_spi_write_block(const struct wifi_hal *hal, uint8_t channel, const uint8_t *data, size_t len);
int wifi_spi_read_block(const struct wifi_hal *hal, uint8_t *out, size_t len);
int wifi_spi_write_mem(const struct wifi_hal *hal, uint32_t address, const uint8_t *data, size_t len);
int wifi_spi_read_status(const struct wifi_hal *hal, uint8_t *status);
#endif
