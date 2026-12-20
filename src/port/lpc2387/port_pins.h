/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Pin connect and fast-GPIO setup of the board, in two stages. */
#ifndef RRC_PORT_PINS_H
#define RRC_PORT_PINS_H

#include <stdint.h>

#include "hal/platform_hal.h"
#include "port/lpc2387/port_board.h"

/* Stage 0 before the hardware revision is known, stage 1 after (hw_rev 0..8, see adc_hardware_revision). */
void port_pins_init(struct port_board *board, enum platform_pin_stage stage, uint8_t hw_rev);

/* One board output driven high at boot; the pin depends on the revision. */
void port_pins_board_output_init(const struct port_board *board);

#endif
