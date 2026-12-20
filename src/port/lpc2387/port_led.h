/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Front-panel LED pins (struct status_led_hal). */
#ifndef RRC_PORT_LED_H
#define RRC_PORT_LED_H

#include "app/status_led.h"
#include "port/lpc2387/port_board.h"

void port_led_fill(struct status_led_hal *hal, const struct port_board *board);

#endif
