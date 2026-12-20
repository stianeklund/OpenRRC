/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "port/lpc2387/port_spi0.h"

#include <stdbool.h>

#include "audio/i2s_audio_io.h"
#include "port/lpc2387/lpc23xx_regs.h"
#include "port/lpc2387/port_gpio.h"

enum { SPSR_SPIF = 0x80, SPI_POLL_LIMIT = 100000, BYTE_LANE_BITS = 8 };

static bool select_pin(const struct port_board *board, enum port_spi0_select select, unsigned *port, unsigned *bit)
{
    struct spi0_cs_line line;
    unsigned lowest = 0;

    if (select != PORT_SPI0_SELECT_CODEC || !spi0_cs_line(SPI0_SELECT_A, board->hw_rev, &line)) {
        return false;
    }
    while (lowest < BYTE_LANE_BITS - 1u && ((line.mask >> lowest) & 1u) == 0) {
        ++lowest;
    }
    *port = line.gpio_port;
    *bit = line.byte_lane * BYTE_LANE_BITS + lowest;
    return true;
}

void port_spi0_transfer(const struct port_board *board, enum port_spi0_select select, uint8_t *buf, size_t len)
{
    unsigned port = 0, bit = 0;
    const bool has_select = select_pin(board, select, &port, &bit);

    if (has_select) {
        gpio_clear(port, bit);   /* active low */
    }
    for (size_t i = 0; i < len; ++i) {
        unsigned polls = 0;

        reg_write(R_S0_SPDR, buf[i]);
        while ((reg_read(R_S0_SPSR) & SPSR_SPIF) == 0 && polls < SPI_POLL_LIMIT) {
            ++polls;
        }
        buf[i] = polls < SPI_POLL_LIMIT ? (uint8_t)reg_read(R_S0_SPDR) : 0xffu;   /* bounded poll; v2.95 waits without limit */
    }
    if (has_select) {
        gpio_set(port, bit);
    }
}
