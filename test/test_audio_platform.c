/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Audio platform composition: codec bus frames, tone voices, speaker mute. */
#include <stdint.h>
#include <string.h>

#include "app/audio_platform.h"
#include "test.h"

struct bus {
    uint8_t words[64][2];
    unsigned count;
    int mask_depth;
    int mask_calls;
};

static void codec_write(void *c, uint8_t b0, uint8_t b1)
{
    struct bus *b = c;

    if (b->count < 64) {
        b->words[b->count][0] = b0;
        b->words[b->count][1] = b1;
    }
    ++b->count;
}

static void irq_mask(void *c, bool masked)
{
    struct bus *b = c;

    b->mask_depth += masked ? 1 : -1;
    ++b->mask_calls;
}

struct rig {
    struct bus bus;
    struct settings settings;
    uint8_t hw_rev;
    struct audio_mixer mixer;
    struct audio_platform plat;
    struct platform_audio_hal hal;
};

static void rig_init(struct rig *r, uint8_t hw_rev)
{
    struct audio_platform_env env;

    memset(r, 0, sizeof *r);
    r->hw_rev = hw_rev;
    env = (struct audio_platform_env){ &r->settings, &r->hw_rev, &r->mixer, NULL, &r->bus, codec_write, irq_mask, NULL };
    audio_platform_init(&r->plat, &env);
    audio_platform_fill(&r->plat, &r->hal);
}

static void test_rate_programs_register_7_and_tone_rate(void)
{
    struct rig r;

    rig_init(&r, 3);
    r.hal.control.codec_set_rate(r.hal.control.ctx, AUDIO_CODEC_WM8510, 16000);
    CHECK_EQ_INT(2, r.bus.count);
    CHECK_EQ_INT(0x0e, r.bus.words[1][0]);   /* register 7 */
    CHECK_EQ_INT(0x06, r.bus.words[1][1]);   /* divider for 16 kHz */
    CHECK_EQ_INT(16, r.plat.tones.rate_khz);
}

static void test_codec_init_uses_settings(void)
{
    struct rig r;
    struct codec_adjust_init_params p;

    rig_init(&r, 6);
    settings_set_number(&r.settings, SETTING_INPPGA, 21);
    settings_set_number(&r.settings, SETTING_MODE, 5);
    audio_platform_codec_params(&r.plat, &p);
    CHECK(p.master);
    CHECK(!p.swap_lr);
    CHECK_EQ_INT(6, p.hw_rev);
    CHECK_EQ_INT(5, p.program_mode);
    CHECK_EQ_INT(21, p.input_pga);
    r.hal.control.codec_init(r.hal.control.ctx, AUDIO_CODEC_WM8985);
    CHECK(r.bus.count > 20);
    /* last register written by the WM8985 sequence is 0x2e = inppga | 0x180 */
    CHECK_EQ_INT((0x2e << 1) | 1, r.bus.words[r.bus.count - 1][0]);
    CHECK_EQ_INT((21 | 0x80) & 0xff, r.bus.words[r.bus.count - 1][1]);
}

static void test_tone_start_stop_masks_irq(void)
{
    struct rig r;
    const struct audio_tone_note note = { 1000, 10, 500 };

    rig_init(&r, 6);
    r.hal.control.tone_start(r.hal.control.ctx, 0, &note, 1);
    CHECK(r.hal.control.tone_playing(r.hal.control.ctx, 0));
    CHECK(!r.hal.control.tone_playing(r.hal.control.ctx, 1));
    r.hal.control.tone_stop(r.hal.control.ctx, 0);
    CHECK(!r.hal.control.tone_playing(r.hal.control.ctx, 0));
    CHECK_EQ_INT(0, r.bus.mask_depth);
    CHECK_EQ_INT(4, r.bus.mask_calls);
}

static void test_tone_release_masks_irq_and_fades(void)
{
    struct rig r;
    const struct audio_tone_note note = { 1000, 0, 1000 };

    rig_init(&r, 6);
    r.hal.control.tone_start(r.hal.control.ctx, 0, &note, 1);
    r.hal.control.tone_release(r.hal.control.ctx, 0, 20);
    CHECK(r.plat.tones.voice[0].hold);
    CHECK_EQ_INT(0, r.bus.mask_depth);
    CHECK_EQ_INT(4, r.bus.mask_calls);
}

static void test_tones_step_reaches_mixer(void)
{
    struct rig r;
    struct audio_tone_mix mix;
    const struct audio_tone_note note = { 1000, 0, 100 };

    rig_init(&r, 6);
    r.hal.control.tone_start(r.hal.control.ctx, 0, &note, 1);
    memset(&mix, 0, sizeof mix);
    r.hal.mixer.tones_step(r.hal.mixer.ctx, &mix);
    CHECK(mix.local_active);
    CHECK_EQ_INT(0, r.hal.mixer.speech_play(r.hal.mixer.ctx));   /* recorder idle */
}

static void test_speaker_mute_follows_ptt(void)
{
    struct rig r;

    rig_init(&r, 6);
    r.hal.speaker_mute(r.hal.ctx, true);
    CHECK(r.mixer.mute);
    r.hal.speaker_mute(r.hal.ctx, false);   /* delay 0: released at once */
    CHECK(!r.mixer.mute);
    settings_set_number(&r.settings, SETTING_FULL_DUPLEX, 1);
    r.hal.speaker_mute(r.hal.ctx, true);
    CHECK(!r.mixer.mute);
    CHECK_EQ_INT(0, r.bus.mask_depth);
}

int main(void)
{
    RUN(test_rate_programs_register_7_and_tone_rate);
    RUN(test_codec_init_uses_settings);
    RUN(test_tone_start_stop_masks_irq);
    RUN(test_tone_release_masks_irq_and_fades);
    RUN(test_tones_step_reaches_mixer);
    RUN(test_speaker_mute_follows_ptt);
    return test_report("audio_platform");
}
