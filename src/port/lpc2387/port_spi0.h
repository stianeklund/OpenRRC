/* SPDX-License-Identifier: GPL-3.0-or-later */
/* SPI0 transfer with the chip-select decode for the devices that share the bus (codec, expander; the flash has its own HAL). */
#ifndef RRC_PORT_SPI0_H
#define RRC_PORT_SPI0_H

#include <stddef.h>
#include <stdint.h>

#include "port/lpc2387/port_board.h"

/* The select numbers of the SPI0 transfer: which device's select line is driven. */
enum port_spi0_select {
    PORT_SPI0_SELECT_NONE = 0,       /* no select line is driven (the decode ignores 0 and 3) */
    PORT_SPI0_SELECT_CODEC = 1,      /* SPI0_SELECT_A */
    PORT_SPI0_SELECT_EXPANDER = 3
};

/* Asserts the select line of `select` (if it has one), exchanges `len` bytes in place, releases the line.
 * The bus must have been set up by the flash start-up before. */
void port_spi0_transfer(const struct port_board *board, enum port_spi0_select select, uint8_t *buf, size_t len);

#endif
