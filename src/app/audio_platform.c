/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "app/audio_platform.h"

#include <string.h>

static struct audio_platform *self(void *ctx) { return ctx; }

static void bus_write(void *ctx, uint8_t byte0, uint8_t byte1)
{
    const struct audio_platform *p = ctx;

    p->env.codec_write(p->env.bus_ctx, byte0, byte1);
}

static void irq_mask(const struct audio_platform *p, bool masked)
{
    if (p->env.audio_irq_mask != NULL)
        p->env.audio_irq_mask(p->env.bus_ctx, masked);
}

static void hal_irq_mask(void *ctx, bool masked) { irq_mask(ctx, masked); }

static void log_text(void *ctx, uint8_t tag, const char *text)
{
    const struct audio_platform *p = ctx;

    if (p->env.log != NULL)
        p->env.log(p->env.bus_ctx, tag, text);
}

void audio_platform_codec_params(const struct audio_platform *p, struct codec_adjust_init_params *out)
{
    const struct settings *s = p->env.settings;

    memset(out, 0, sizeof *out);
    out->master = true;       /* master flag 1, no left/right swap */
    out->swap_lr = false;
    out->hw_rev = *p->env.hw_rev;
    out->program_mode = (uint8_t)settings_get_number(s, SETTING_MODE);
    out->is_panel = settings_is_control_panel(s);
    out->input_preamp = settings_get_number(s, SETTING_INPPREAMP) != 0;
    out->input_attenuation = (uint8_t)settings_get_number(s, SETTING_INP_ATTENUATION);
    out->dac_gain = (uint16_t)settings_get_number(s, SETTING_DACDIGVOL16);
    out->input_pga = (uint8_t)settings_get_number(s, SETTING_INPPGA);
}

/* ---- audio_control_hal: codec ---- */

static void codec_init(void *ctx, enum audio_codec_type type)
{
    struct audio_platform *p = self(ctx);
    struct codec_adjust_init_params params;

    audio_platform_codec_params(p, &params);
    codec_adjust_init(&p->codec, type, &params);
}

static void codec_power_down(void *ctx, enum audio_codec_type type)
{
    codec_adjust_power_down(&self(ctx)->codec, type);
}

/* The tone voices need the codec's rate in kHz. */
static void codec_set_rate(void *ctx, enum audio_codec_type type, uint16_t hz)
{
    struct audio_platform *p = self(ctx);

    codec_adjust_set_rate(&p->codec, type, hz);
    p->tones.rate_khz = (uint8_t)(hz / 1000u);
}

static void codec_set_highpass(void *ctx, enum audio_codec_type type, uint8_t value)
{
    codec_adjust_set_highpass(&self(ctx)->codec, type, value);
}

static void codec_set_bypass(void *ctx, enum audio_codec_type type, bool on)
{
    codec_adjust_bypass(&self(ctx)->codec, type, on);
}

/* ---- audio_control_hal: tones ---- */

static void tone_start(void *ctx, unsigned voice, const struct audio_tone_note *notes, unsigned count)
{
    struct audio_platform *p = self(ctx);

    irq_mask(p, true);
    tone_voices_start(&p->tones, voice, notes, count);
    irq_mask(p, false);
}

static void tone_stop(void *ctx, unsigned voice)
{
    struct audio_platform *p = self(ctx);

    irq_mask(p, true);
    tone_voices_stop(&p->tones, voice);
    irq_mask(p, false);
}

static bool tone_playing(void *ctx, unsigned voice) { return tone_voices_playing(&self(ctx)->tones, voice); }

static void tone_release(void *ctx, unsigned voice, uint16_t ms)
{
    struct audio_platform *p = self(ctx);

    irq_mask(p, true);
    tone_voices_release(&p->tones, voice, ms);
    irq_mask(p, false);
}

/* ---- audio_mixer_hal ---- */

static int32_t speech_play(void *ctx) { return speech_play_sample(&self(ctx)->speech); }
static void speech_record(void *ctx, int32_t sample) { speech_record_sample(&self(ctx)->speech, sample); }
static void tones_step(void *ctx, struct audio_tone_mix *out) { tone_voices_step(&self(ctx)->tones, out); }

/* ---- speaker mute around PTT ---- */

static void speaker_mute(void *ctx, bool mute)
{
    struct audio_platform *p = self(ctx);

    irq_mask(p, true);
    audio_mixer_ptt_mute(p->env.mixer, mute, settings_get_number(p->env.settings, SETTING_FULL_DUPLEX) != 0,
                         (uint16_t)settings_get_number(p->env.settings, SETTING_PTT_OFF_MUTE_DELAY));
    irq_mask(p, false);
}

static void speech_irq_mask(void *ctx, bool masked) { irq_mask(ctx, masked); }

void audio_platform_init(struct audio_platform *p, const struct audio_platform_env *env)
{
    const struct codec_adjust_hal bus = { p, bus_write };
    const struct speech_hal speech_hal = { p, speech_irq_mask, log_text };

    memset(p, 0, sizeof *p);
    p->env = *env;
    codec_adjust_init_state(&p->codec, &bus);
    tone_voices_init(&p->tones);
    speech_init(&p->speech, env->flash, &speech_hal);
}

void audio_platform_fill(struct audio_platform *p, struct platform_audio_hal *hal)
{
    hal->ctx = p;
    hal->control.ctx = p;
    hal->control.log = log_text;
    hal->control.codec_init = codec_init;
    hal->control.codec_power_down = codec_power_down;
    hal->control.codec_set_rate = codec_set_rate;
    hal->control.codec_set_highpass = codec_set_highpass;
    hal->control.codec_set_bypass = codec_set_bypass;
    hal->control.tone_start = tone_start;
    hal->control.tone_stop = tone_stop;
    hal->control.tone_playing = tone_playing;
    hal->control.tone_release = tone_release;
    hal->mixer.ctx = p;
    hal->mixer.speech_play = speech_play;
    hal->mixer.speech_record = speech_record;
    hal->mixer.tones_step = tones_step;
    hal->mixer.log = log_text;
    hal->speaker_mute = speaker_mute;
    hal->irq_mask = hal_irq_mask;
}
