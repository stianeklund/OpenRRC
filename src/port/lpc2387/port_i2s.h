/* SPDX-License-Identifier: GPL-3.0-or-later */
/* I2S codec sample path (struct i2s_audio_hal): FIFO access, bring-up steps, interrupt entry. */
#ifndef RRC_PORT_I2S_H
#define RRC_PORT_I2S_H

#include "audio/i2s_audio_io.h"

void port_i2s_fill(struct i2s_audio_hal *hal);

#endif
