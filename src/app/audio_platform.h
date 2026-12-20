/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Audio side of the platform interface that is logic, not registers:
 * the codec register file, the two tone voices, the speech ring and the speaker mute rule, bound to
 * `struct platform_audio_hal`. The port supplies only the codec control-bus write and an interrupt mask. */
#ifndef RRC_APP_AUDIO_PLATFORM_H
#define RRC_APP_AUDIO_PLATFORM_H

#include <stdbool.h>
#include <stdint.h>

#include "hal/platform_hal.h"
#include "audio/audio_mixer.h"
#include "audio/codec_adjust.h"
#include "audio/speech.h"
#include "audio/tone_voice.h"
#include "io/spi_flash.h"
#include "settings/settings.h"
#include "util/log_line.h"

/* What the port hands in. The pointers must outlive the audio platform; the values behind them are read at call time. */
struct audio_platform_env {
    const struct settings *settings;
    const uint8_t *hw_rev;                    /* hardware revision */
    struct audio_mixer *mixer;
    struct spi_flash *flash;                  /* speech recorder storage */
    void *bus_ctx;
    /* Codec control word on the 3-wire/SPI bus: the two bytes of codec_adjust_hal.write. */
    void (*codec_write)(void *bus_ctx, uint8_t byte0, uint8_t byte1);
    /* Mask (true) / unmask the audio interrupt: tone and speech state is shared with the audio tick. May be NULL. */
    void (*audio_irq_mask)(void *bus_ctx, bool masked);
    log_fn log;   /* may be NULL */
};

struct audio_platform {
    struct audio_platform_env env;
    struct codec_adjust codec;
    struct tone_voices tones;
    struct speech speech;
};

void audio_platform_init(struct audio_platform *p, const struct audio_platform_env *env);

/* Fills control (codec, tones), mixer (speech, tones) and speaker_mute of `hal`; the i2s member is the port's. */
void audio_platform_fill(struct audio_platform *p, struct platform_audio_hal *hal);

/* Codec initialisation inputs from the settings and board facts. */
void audio_platform_codec_params(const struct audio_platform *p, struct codec_adjust_init_params *out);

#endif
