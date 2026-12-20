/* SPDX-License-Identifier: GPL-3.0-or-later */
/* SPI0 master and the serial flash chip select (struct spi_flash_hal). */
#ifndef RRC_PORT_SPI_FLASH_H
#define RRC_PORT_SPI_FLASH_H

#include "io/spi_flash.h"
#include "port/lpc2387/port_board.h"

/* `board` supplies the hardware revision for the chip-select pin; it must outlive the HAL. */
void port_spi_flash_fill(struct spi_flash_hal *hal, const struct port_board *board);

#endif
