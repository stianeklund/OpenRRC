/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Radio-side GPIO (platform_gpio_hal) and the TIMER0 pulse link (platform_radio_hal pulse members). */
#ifndef RRC_PORT_RADIO_IO_H
#define RRC_PORT_RADIO_IO_H

#include "hal/platform_hal.h"

void port_gpio_fill(struct platform_gpio_hal *hal);

/* pulse_play, pulse_ptt_frame, pulse_capture_init, pulse_trace and mute_sequence_take; the other radio members stay as set by the caller. */
void port_pulse_fill(struct platform_radio_hal *hal);

#endif
