/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Audio mode, volumes, tones and codec dispatch of the RRC-1258. */
#ifndef RRC_AUDIO_CONTROL_H
#define RRC_AUDIO_CONTROL_H

#include <stdbool.h>
#include <stdint.h>

#include "audio/audio_mixer.h"
#include "audio/i2s_audio_io.h"
#include "util/log_line.h"

/* ---- tones ---- */

enum {
    AUDIO_TONE_COUNT = 8,
    AUDIO_TONE_NOTES_MAX = 16,
    AUDIO_TONE_NONE = 0xff,
    AUDIO_TONE_LEVEL_SILENT = 99,       /* attenuation of a pause: never overridden */
    AUDIO_TONE_LEVEL_OVERRIDE_MAX = 98
};

struct audio_tone_note {
    uint16_t freq_hz;
    uint8_t level_db;      /* attenuation, 0 = loudest */
    uint16_t duration_ms;
};

/* Built-in tones (the tone table); NULL if `tone` is out of range. */
const struct audio_tone_note *audio_tone_table(unsigned tone, unsigned *count);

/* ---- volumes ---- */

enum {
    AUDIO_VOLUME_DOWN = 0xf0,
    AUDIO_VOLUME_UP = 0xf1,         /* stops at the top */
    AUDIO_VOLUME_CYCLE = 0xf2,      /* wraps to 0 after the top */
    AUDIO_MIC_LEVELS = 4,
    AUDIO_SPK_LEVELS = 8
};

struct audio_gain {
    int32_t factor_q31;
    bool plus6db;
};

/* ---- audio mode ---- */

enum audio_path_state {
    AUDIO_PATH_IDLE = 0,
    AUDIO_PATH_DUPLEX = 1,
    AUDIO_PATH_SIMPLEX_SPK = 2,
    AUDIO_PATH_SIMPLEX_MIC = 3,
    AUDIO_PATH_SILENT = 4,
    AUDIO_PATH_TONE_HOLD = 5,       /* powers the codec for a local tone */
    AUDIO_PATH_TEST_HOLD = 6,
    AUDIO_PATH_RELEASE = 7,         /* tone/test finished */
    AUDIO_PATH_BOTH_OPEN = 8,
    AUDIO_PATH_UNSET = 0xff
};

struct audio_mix_preset {
    bool duplex;
    uint16_t spk_attenuation_db;
    uint16_t mic_attenuation_db;
};

/* ---- codec ---- */

enum audio_codec_type { AUDIO_CODEC_UNKNOWN = 0, AUDIO_CODEC_WM8510 = 1, AUDIO_CODEC_WM8985 = 2 };

struct audio_control_hal {
    void *ctx;
    log_fn log;
    /* codec register work (module codec_adjust); `type` is WM8510 or WM8985, never UNKNOWN */
    void (*codec_init)(void *ctx, enum audio_codec_type type);
    void (*codec_power_down)(void *ctx, enum audio_codec_type type);
    void (*codec_set_rate)(void *ctx, enum audio_codec_type type, uint16_t hz);
    void (*codec_set_highpass)(void *ctx, enum audio_codec_type type, uint8_t value);
    void (*codec_set_bypass)(void *ctx, enum audio_codec_type type, bool on);
    /* tone voices (0 = speaker, 1 = transmit path) */
    void (*tone_start)(void *ctx, unsigned voice, const struct audio_tone_note *notes, unsigned count);
    void (*tone_stop)(void *ctx, unsigned voice);
    bool (*tone_playing)(void *ctx, unsigned voice);
    /* keyer sidetone: cut the running step `ms` from now and fade out */
    void (*tone_release)(void *ctx, unsigned voice, uint16_t ms);
};

/* Settings and board data read at call time; the owner updates them. */
struct audio_control_settings {
    bool control_panel;            /* "Control panel" */
    bool disable_tones;            /* "Disable audio tones" */
    uint8_t tone_db;               /* "Audio tones -db [70-0]", 0 = use the table */
    uint8_t default_mic_volume;    /* setting: the level applied on every entry into idle */
    uint8_t default_spk_volume;    /* setting */
    uint8_t debug_level;
    uint8_t board_revision;
    uint8_t high_filter;           /* "Codec inp HPF Hz": read live by the audio coding path */
};

struct audio_tone_player {
    uint8_t index;
    uint8_t mode;          /* bit 0 local voice, bit 1 remote voice */
    uint16_t duration_ms;
    uint16_t countdown;    /* 10 ms ticks to the next replay */
    uint8_t repeat;        /* plays still to come, 1 = last, 0 = forever */
};

struct audio_control {
    struct audio_control_hal hal;
    struct audio_control_settings settings;
    struct audio_mixer_switches *switches;
    struct i2s_audio_io *i2s;

    uint8_t state;
    uint8_t hold_tone;     /* 5 while a local tone needs the codec, else 7 */
    uint8_t hold_test;     /* 6 while the test path needs the codec, else 7 */
    uint8_t path_source[2];
    struct audio_mix_preset preset;

    uint8_t mic_index;
    uint8_t spk_index;
    struct audio_gain mic_gain;
    struct audio_gain spk_gain;
    struct audio_tone_player tone;

    enum audio_codec_type codec_type;
    uint16_t codec_rate_hz;
    uint8_t codec_rate_khz;
    uint8_t codec_highpass;
    uint16_t codec_shadow_hz[2];  /* last programmed rate per type (WM8510, WM8985) */
};

void audio_control_init(struct audio_control *c, const struct audio_control_hal *hal,
                        const struct audio_control_settings *settings, struct audio_mixer_switches *switches,
                        struct i2s_audio_io *i2s);

/* Volume commands: AUDIO_VOLUME_* or an absolute level. Return the new level. */
uint8_t audio_control_mic_volume(struct audio_control *c, uint8_t command);
uint8_t audio_control_spk_volume(struct audio_control *c, uint8_t command, bool feedback_tone);

/* Tones (modes: 1 local, 2 remote, 3 both). `repeat` 0 = forever. */
void audio_control_tone_play(struct audio_control *c, uint8_t mode, uint8_t tone, uint16_t duration_ms,
                             uint8_t repeat);
void audio_control_tone_tick(struct audio_control *c);                 /* every 10 ms */
void audio_control_tone_stop(struct audio_control *c, bool keep_index);
bool audio_control_tone_active(const struct audio_control *c);

/* Audio mode. `source` != 0 selects the path source 1 or 2.
 * Returns the mode afterwards. */
uint8_t audio_control_set_path_state(struct audio_control *c, uint8_t state, uint8_t source);

/* Codec. */
void audio_control_codec_detect(struct audio_control *c, uint8_t highpass_setting);
void audio_control_set_codec_rate(struct audio_control *c, uint16_t hz);
/* High-pass with the copy taken by `audio_control_codec_detect` (what the codec init uses). */
void audio_control_apply_highpass(struct audio_control *c);
void audio_control_codec_init(struct audio_control *c);
void audio_control_codec_power_down(struct audio_control *c);
void audio_control_set_bypass(struct audio_control *c, bool on);

/* Bindings for struct audio_coding_hal: audio_coding_hal h = {c, audio_control_coding_set_rate,
 * audio_control_coding_apply_highpass,
 * audio_control_coding_current_rate}. The high-pass binding applies the live setting
 * (`audio_control_settings.high_filter`), not the copy of the codec init. */
void audio_control_coding_set_rate(void *ctx, uint16_t hz);
void audio_control_coding_apply_highpass(void *ctx);
uint16_t audio_control_coding_current_rate(void *ctx);

#endif
