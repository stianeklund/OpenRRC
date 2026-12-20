/* SPDX-License-Identifier: GPL-3.0-or-later */
/* SPI GPIO expander start-up (platform_system_hal.io_expander_init). */
#ifndef RRC_PORT_EXPANDER_H
#define RRC_PORT_EXPANDER_H

#include "hal/platform_hal.h"
#include "port/lpc2387/port_board.h"

/* Sets io_expander_init only. `board` must outlive the HAL. */
void port_expander_fill(struct platform_system_hal *hal, const struct port_board *board);

#endif
