/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "port/lpc2387/port_spi_flash.h"

#include <stddef.h>

#include "audio/i2s_audio_io.h"
#include "port/lpc2387/lpc23xx_regs.h"
#include "port/lpc2387/port_gpio.h"

/* SPI0 master setup: PCLK_SPI = CCLK/2, power, SPCCR 8, master 8-bit mode 0 MSB first. */
enum {
    PCLKSEL0_SPI_MASK = 0x30000,
    PCLKSEL0_SPI_CCLK_DIV2 = 0x20000,
    PCONP_SPI = 0x100,
    SPCCR_DIVIDER = 8,
    SPCR_MASTER = 0x20,
    SPSR_SPIF = 0x80,
    /* v2.95 polls SPIF without a limit; the poll bound is a deviation. One byte takes 16 CCLK * 2 ... < 1 us. */
    SPI_POLL_LIMIT = 100000,
    BYTE_LANE_BITS = 8
};

static bool spi_bus_init(void *ctx)
{
    (void)ctx;
    reg_write(R_SCB_PCLKSEL0, (reg_read(R_SCB_PCLKSEL0) & ~(uint32_t)PCLKSEL0_SPI_MASK) | PCLKSEL0_SPI_CCLK_DIV2);
    reg_or(R_SCB_PCONP, PCONP_SPI);
    reg_write(R_S0_SPCR, 0);
    reg_write(R_S0_SPCCR, SPCCR_DIVIDER);
    reg_write(R_S0_SPCR, SPCR_MASTER);
    return true;
}

static unsigned lowest_bit(uint8_t mask)
{
    unsigned bit = 0;
    while (bit < BYTE_LANE_BITS - 1u && ((mask >> bit) & 1u) == 0) {
        ++bit;
    }
    return bit;
}

static void spi_select(void *ctx, bool asserted)
{
    const struct port_board *board = ctx;
    struct spi0_cs_line line;
    if (!spi0_cs_line(SPI0_SELECT_FLASH, board->hw_rev, &line)) {
        return;
    }
    gpio_write(line.gpio_port, line.byte_lane * BYTE_LANE_BITS + lowest_bit(line.mask), !asserted);   /* active low */
}

static void spi_exchange(void *ctx, uint8_t *buf, size_t len)
{
    (void)ctx;
    for (size_t i = 0; i < len; ++i) {
        reg_write(R_S0_SPDR, buf[i]);
        unsigned polls = 0;
        while ((reg_read(R_S0_SPSR) & SPSR_SPIF) == 0 && polls < SPI_POLL_LIMIT) {
            ++polls;
        }
        buf[i] = polls < SPI_POLL_LIMIT ? (uint8_t)reg_read(R_S0_SPDR) : 0xffu;
    }
}

void port_spi_flash_fill(struct spi_flash_hal *hal, const struct port_board *board)
{
    hal->ctx = (void *)(uintptr_t)board;
    hal->bus_init = spi_bus_init;
    hal->select = spi_select;
    hal->exchange = spi_exchange;
    hal->idle = NULL;
    hal->log = NULL;
}
