/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Codec control bus, tone voices, speech ring and speaker mute on the LPC2387 (platform_audio_hal minus the I2S member). */
#ifndef RRC_PORT_AUDIO_H
#define RRC_PORT_AUDIO_H

#include "app/app_main.h"
#include "app/audio_platform.h"
#include "port/lpc2387/port_board.h"

/* Binds the audio platform to `app` (settings, mixer, flash) and `board` (chip-select decode) and fills `hal`. */
void port_audio_fill(struct platform_audio_hal *hal, struct app *app, const struct port_board *board);

/* The audio platform instance (the console needs its codec register file). */
struct audio_platform *port_audio(void);

#endif
