/* SPDX-License-Identifier: GPL-3.0-or-later */
/* SPI GPIO expander start-up of the RRC-1258.
 * Three-byte register frames on SPI0 "port 3"; the register map is that of an MCP23S17-class part. No hardware access here. */
#ifndef RRC_IO_SPI_EXPANDER_H
#define RRC_IO_SPI_EXPANDER_H

#include <stdint.h>

enum {
    SPI_EXPANDER_FRAME_LEN = 3,
    SPI_EXPANDER_WRITE = 0x40,
    SPI_EXPANDER_READ = 0x41,
    SPI_EXPANDER_REG_IODIRA = 0x00,
    SPI_EXPANDER_REG_IODIRB = 0x01,
    SPI_EXPANDER_REG_GPIOA = 0x12,
    SPI_EXPANDER_REG_GPIOB = 0x13,
    SPI_EXPANDER_SENSE_MASK = 0x40,      /* bit of GPIOA the routine returns */
    SPI_EXPANDER_PROBE_GPIOA = 0xe4,     /* values written before the first read */
    SPI_EXPANDER_PROBE_IODIRA = 0xe4,
    SPI_EXPANDER_RUN_GPIOA = 0xa4,
    SPI_EXPANDER_RUN_IODIRA = 0xa4,
    SPI_EXPANDER_RUN_IODIRB = 0x00,
    SPI_EXPANDER_SHADOW_A = 0x09,        /* final output levels, port A */
    SPI_EXPANDER_SHADOW_B = 0xe0         /* final output levels, port B */
};

struct spi_expander_hal {
    void *ctx;
    /* Full-duplex exchange of one frame; the reply replaces the frame contents. No chip select is driven for this port. */
    void (*transfer)(void *ctx, uint8_t frame[SPI_EXPANDER_FRAME_LEN]);
};

struct spi_expander {
    struct spi_expander_hal hal;
    uint8_t shadow_a;
    uint8_t shadow_b;
    uint8_t last_read_a;    /* reply of the last GPIOA read */
};

/* Runs the nine start-up frames. Returns `GPIOA & 0x40` of the first read (as v2.95 does; its caller discards it). */
uint8_t spi_expander_start(struct spi_expander *e, const struct spi_expander_hal *hal);

#endif
