/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Audio mode, volumes, tones and codec dispatch. */
#include "audio/audio_control.h"
#include "util/fmt.h"

#include <string.h>

/* ---- tone table ---- */

#define NOTE(f, l, d) {(f), (l), (d)}

static const struct audio_tone_note TONE_0[] = {NOTE(2000, 16, 100)};
static const struct audio_tone_note TONE_1[] = {NOTE(1000, 30, 400)};
static const struct audio_tone_note TONE_2[] = {NOTE(2000, 30, 400)};
static const struct audio_tone_note TONE_3[] = {NOTE(425, 30, 1000)};
static const struct audio_tone_note TONE_4[] = {
    NOTE(1000, 30, 100), NOTE(0, 99, 50), NOTE(2000, 30, 100), NOTE(0, 99, 50), NOTE(1000, 30, 100),
    NOTE(0, 99, 50),     NOTE(2000, 30, 100), NOTE(0, 99, 50), NOTE(1000, 30, 100), NOTE(0, 99, 50),
    NOTE(2000, 30, 100), NOTE(0, 99, 50),     NOTE(1000, 30, 100)};
static const struct audio_tone_note TONE_5[] = {NOTE(425, 30, 250)};
static const struct audio_tone_note TONE_6[] = {
    NOTE(500, 30, 100), NOTE(1000, 25, 100), NOTE(1500, 20, 100), NOTE(2000, 15, 100), NOTE(2500, 10, 100),
    NOTE(2000, 15, 100), NOTE(1500, 20, 100), NOTE(1000, 25, 100), NOTE(500, 30, 100)};
static const struct audio_tone_note TONE_7[] = {NOTE(950, 30, 330), NOTE(1400, 30, 330), NOTE(1800, 30, 330)};

#undef NOTE

static const struct {
    const struct audio_tone_note *notes;
    unsigned count;
} TONES[AUDIO_TONE_COUNT] = {
    {TONE_0, sizeof TONE_0 / sizeof TONE_0[0]}, {TONE_1, sizeof TONE_1 / sizeof TONE_1[0]},
    {TONE_2, sizeof TONE_2 / sizeof TONE_2[0]}, {TONE_3, sizeof TONE_3 / sizeof TONE_3[0]},
    {TONE_4, sizeof TONE_4 / sizeof TONE_4[0]}, {TONE_5, sizeof TONE_5 / sizeof TONE_5[0]},
    {TONE_6, sizeof TONE_6 / sizeof TONE_6[0]}, {TONE_7, sizeof TONE_7 / sizeof TONE_7[0]},
};

const struct audio_tone_note *audio_tone_table(unsigned tone, unsigned *count)
{
    if (tone >= AUDIO_TONE_COUNT)
        return NULL;
    *count = TONES[tone].count;
    return TONES[tone].notes;
}

static const int8_t MIC_DB[AUDIO_MIC_LEVELS] = {-12, -6, 0, 6};
static const int8_t SPK_DB[AUDIO_SPK_LEVELS] = {-15, -12, -9, -6, -3, 0, 3, 6};

enum {
    TONE_VOICE_LOCAL = 0,
    TONE_VOICE_REMOTE = 1,
    TONE_FEEDBACK_STEP = 1,        /* tone for a speaker level other than 0 dB */
    TONE_FEEDBACK_UNITY = 2,
    DEBUG_TONE_PLAY = 2,           /* log "tone started" from this level up */
    DEBUG_TONE_STOP = 3            /* log "tone stopped" at exactly this level */
};

static void log_text(struct audio_control *c, const char *text)
{
    if (c->hal.log != NULL)
        c->hal.log(c->hal.ctx, LOG_TAG(LOG_AUDIO, LOG_INFO), text);
}

static void log_value(struct audio_control *c, const char *format, int value)
{
    char text[48];

    (void)fmt_snprintf(text, sizeof text, format, value);
    log_text(c, text);
}

void audio_control_init(struct audio_control *c, const struct audio_control_hal *hal,
                        const struct audio_control_settings *settings, struct audio_mixer_switches *switches,
                        struct i2s_audio_io *i2s)
{
    memset(c, 0, sizeof *c);
    c->hal = *hal;
    c->settings = *settings;
    c->switches = switches;
    c->i2s = i2s;
    c->state = AUDIO_PATH_UNSET;
    c->hold_tone = AUDIO_PATH_RELEASE;
    c->hold_test = AUDIO_PATH_RELEASE;
    c->tone.index = AUDIO_TONE_NONE;
    /* Start values until the settings are applied: path source 1, duplex, unity gains, 8 kHz codec rate (the rate is
     * read back by audio_control_codec_detect). */
    c->path_source[0] = c->path_source[1] = 1;
    c->preset.duplex = true;
    c->mic_gain.factor_q31 = c->spk_gain.factor_q31 = INT32_MAX;
    c->codec_shadow_hz[0] = 8000;
    c->codec_shadow_hz[1] = 8000;
}

/* ---- volumes ---- */

/* Table gain for the total `db` of a level: a = 6 - db; a >= 6 attenuates by a-6, a <= 5 by a and adds 6 dB. */
static void gain_set(struct audio_gain *g, int db)
{
    uint8_t a = (uint8_t)(6 - db);

    if (a >= 6) {
        g->factor_q31 = audio_dsp_gain_q31((unsigned)a - 6u);
        g->plus6db = false;
    } else {
        g->factor_q31 = audio_dsp_gain_q31(a);
        g->plus6db = true;
    }
}

static uint8_t step_level(uint8_t level, uint8_t top, uint8_t command)
{
    switch (command) {
    case AUDIO_VOLUME_UP:
        return level < top ? (uint8_t)(level + 1) : level;
    case AUDIO_VOLUME_CYCLE:
        return level < top ? (uint8_t)(level + 1) : 0;
    case AUDIO_VOLUME_DOWN:
        return level > 0 ? (uint8_t)(level - 1) : 0;
    default:
        return command < top ? command : top;
    }
}

uint8_t audio_control_mic_volume(struct audio_control *c, uint8_t command)
{
    c->mic_index = step_level(c->mic_index, AUDIO_MIC_LEVELS - 1, command);
    log_value(c, "audio: mic level %d dB\n", MIC_DB[c->mic_index]);
    gain_set(&c->mic_gain, MIC_DB[c->mic_index]);
    return c->mic_index;
}

uint8_t audio_control_spk_volume(struct audio_control *c, uint8_t command, bool feedback_tone)
{
    c->spk_index = step_level(c->spk_index, AUDIO_SPK_LEVELS - 1, command);
    log_value(c, "audio: speaker level %d dB\n", SPK_DB[c->spk_index]);
    gain_set(&c->spk_gain, SPK_DB[c->spk_index]);
    if (feedback_tone)
        audio_control_tone_play(c, 1, SPK_DB[c->spk_index] != 0 ? TONE_FEEDBACK_STEP : TONE_FEEDBACK_UNITY, 0, 0);
    return c->spk_index;
}

/* ---- tones ---- */

void audio_control_tone_play(struct audio_control *c, uint8_t mode, uint8_t tone, uint16_t duration_ms,
                             uint8_t repeat)
{
    struct audio_tone_note notes[AUDIO_TONE_NOTES_MAX];
    unsigned count = 0;
    const struct audio_tone_note *table = audio_tone_table(tone, &count);

    if (!c->settings.control_panel || c->settings.disable_tones || table == NULL)
        return;
    if (c->settings.debug_level >= DEBUG_TONE_PLAY)
        log_value(c, "audio: tone %d started\n", tone);

    if (count > AUDIO_TONE_NOTES_MAX)
        count = AUDIO_TONE_NOTES_MAX;
    for (unsigned i = 0; i < count; ++i) {
        notes[i] = table[i];
        if (c->settings.tone_db != 0 && notes[i].level_db <= AUDIO_TONE_LEVEL_OVERRIDE_MAX)
            notes[i].level_db = c->settings.tone_db;
    }

    if (mode == 1 || mode == 3) {
        (void)audio_control_set_path_state(c, AUDIO_PATH_TONE_HOLD, 0);
        if (c->hal.tone_start != NULL)
            c->hal.tone_start(c->hal.ctx, TONE_VOICE_LOCAL, notes, count);
    }
    if (mode == 2 || mode == 3) {
        if (c->hal.tone_start != NULL)
            c->hal.tone_start(c->hal.ctx, TONE_VOICE_REMOTE, notes, count);
    }
    c->tone.mode = mode;
    c->tone.index = tone;
    c->tone.duration_ms = duration_ms;
    c->tone.countdown = (uint16_t)(duration_ms / 10u);
    c->tone.repeat = repeat;
}

bool audio_control_tone_active(const struct audio_control *c)
{
    return c->tone.index != AUDIO_TONE_NONE && c->hal.tone_playing != NULL &&
           c->hal.tone_playing(c->hal.ctx, TONE_VOICE_LOCAL);
}

void audio_control_tone_stop(struct audio_control *c, bool keep_index)
{
    if (c->settings.debug_level == DEBUG_TONE_STOP)
        log_text(c, "audio: tone stopped\n");
    if (!keep_index)
        c->tone.index = AUDIO_TONE_NONE;
    if (c->hal.tone_stop != NULL) {
        c->hal.tone_stop(c->hal.ctx, TONE_VOICE_LOCAL);
        c->hal.tone_stop(c->hal.ctx, TONE_VOICE_REMOTE);
    }
    (void)audio_control_set_path_state(c, AUDIO_PATH_RELEASE, 0);
}

void audio_control_tone_tick(struct audio_control *c)
{
    struct audio_tone_player *t = &c->tone;

    if (t->index == AUDIO_TONE_NONE)
        return;
    if (t->countdown != 0) {
        --t->countdown;
        if (t->countdown == 0 && t->repeat != 1) {
            if (t->repeat != 0)
                --t->repeat;
            audio_control_tone_play(c, t->mode, t->index, t->duration_ms, t->repeat);
        }
    }
    if (!audio_control_tone_active(c))
        audio_control_tone_stop(c, t->countdown != 0);
}

/* ---- codec ---- */

static enum audio_codec_type effective_type(const struct audio_control *c)
{
    return c->codec_type == AUDIO_CODEC_WM8985 ? AUDIO_CODEC_WM8985 : AUDIO_CODEC_WM8510;
}

static uint16_t *shadow_rate(struct audio_control *c)
{
    return &c->codec_shadow_hz[effective_type(c) == AUDIO_CODEC_WM8985 ? 1 : 0];
}

void audio_control_codec_detect(struct audio_control *c, uint8_t highpass_setting)
{
    if (c->settings.board_revision <= 5) {
        log_text(c, "audio: codec WM8510\n");
        c->codec_type = AUDIO_CODEC_WM8510;
    } else {
        log_text(c, "audio: codec WM8985\n");
        c->codec_type = AUDIO_CODEC_WM8985;
    }
    c->codec_rate_hz = *shadow_rate(c);
    c->codec_rate_khz = (uint8_t)(c->codec_rate_hz / 1000u);
    c->codec_highpass = highpass_setting;
}

void audio_control_set_codec_rate(struct audio_control *c, uint16_t hz)
{
    if (c->hal.codec_set_rate != NULL)
        c->hal.codec_set_rate(c->hal.ctx, effective_type(c), hz);
    *shadow_rate(c) = hz;
    c->codec_rate_hz = hz;
    c->codec_rate_khz = (uint8_t)(hz / 1000u);
}

static void apply_highpass_code(struct audio_control *c, uint8_t value)
{
    if (c->codec_rate_hz == 12000 && value >= 2)
        value = (uint8_t)(value - 2);
    if (c->hal.codec_set_highpass != NULL)
        c->hal.codec_set_highpass(c->hal.ctx, effective_type(c), value);
}

void audio_control_apply_highpass(struct audio_control *c)
{
    apply_highpass_code(c, c->codec_highpass);
}

void audio_control_codec_init(struct audio_control *c)
{
    if (c->hal.codec_init != NULL)
        c->hal.codec_init(c->hal.ctx, effective_type(c));
    audio_control_set_codec_rate(c, c->codec_rate_hz);
    audio_control_apply_highpass(c);
}

void audio_control_codec_power_down(struct audio_control *c)
{
    if (c->hal.codec_power_down != NULL)
        c->hal.codec_power_down(c->hal.ctx, effective_type(c));
}

void audio_control_set_bypass(struct audio_control *c, bool on)
{
    if (c->hal.codec_set_bypass != NULL)
        c->hal.codec_set_bypass(c->hal.ctx, effective_type(c), on);
}

void audio_control_coding_set_rate(void *ctx, uint16_t hz)
{
    audio_control_set_codec_rate(ctx, hz);
}

uint16_t audio_control_coding_current_rate(void *ctx)
{
    const struct audio_control *c = ctx;

    return c->codec_rate_hz;
}

void audio_control_coding_apply_highpass(void *ctx)
{
    struct audio_control *c = ctx;

    apply_highpass_code(c, c->settings.high_filter);
}

/* ---- audio mode ---- */

enum preset { PRESET_DUPLEX = 0, PRESET_MIC_OPEN = 1, PRESET_SPK_OPEN = 2, PRESET_CLOSED = 3, PRESET_BOTH_OPEN = 4 };

static void apply_preset(struct audio_control *c, enum preset p)
{
    static const uint16_t ATTENUATION[5][2] = {{6, 6}, {60, 0}, {0, 60}, {60, 60}, {0, 0}};

    c->preset.duplex = p == PRESET_DUPLEX;
    c->preset.spk_attenuation_db = ATTENUATION[p][0];
    c->preset.mic_attenuation_db = ATTENUATION[p][1];
}

static void set_paths(struct audio_control *c, bool rx_to_dac, bool tx_enabled)
{
    if (c->switches != NULL) {
        c->switches->rx_to_dac = rx_to_dac;
        c->switches->tx_enabled = tx_enabled;
    }
}

static void i2s_power(struct audio_control *c, bool on)
{
    if (c->i2s == NULL)
        return;
    if (on)
        (void)i2s_audio_start(c->i2s);
    else
        i2s_audio_stop(c->i2s);
}

static void wake_codec(struct audio_control *c)
{
    i2s_power(c, true);
    audio_control_codec_init(c);
}

static void sleep_codec(struct audio_control *c)
{
    audio_control_codec_power_down(c);
    i2s_power(c, false);
}

/* The modes that carry audio: wake the codec, open both paths, pick a preset. */
static uint8_t open_mode(struct audio_control *c, uint8_t state, const char *name, enum preset p)
{
    log_text(c, name);
    wake_codec(c);
    set_paths(c, true, true);
    apply_preset(c, p);
    c->state = state;
    return state;
}

uint8_t audio_control_set_path_state(struct audio_control *c, uint8_t state, uint8_t source)
{
    if (source != 0) {
        c->path_source[0] = source == 2 ? 2 : 1;
        c->path_source[1] = c->path_source[0];
    }

    switch (state) {
    case AUDIO_PATH_IDLE:
        log_text(c, "audio: path idle\n");
        apply_preset(c, PRESET_CLOSED);
        set_paths(c, false, false);
        if (c->hold_tone != AUDIO_PATH_TONE_HOLD && c->hold_test != AUDIO_PATH_TEST_HOLD)
            sleep_codec(c);
        if (c->state == AUDIO_PATH_UNSET)
            (void)audio_control_spk_volume(c, c->settings.default_spk_volume, false);
        if (c->state != AUDIO_PATH_IDLE)
            (void)audio_control_mic_volume(c, c->settings.default_mic_volume);
        c->state = AUDIO_PATH_IDLE;
        return AUDIO_PATH_IDLE;
    case AUDIO_PATH_DUPLEX:
        return open_mode(c, state, "audio: path duplex\n", PRESET_DUPLEX);
    case AUDIO_PATH_SIMPLEX_SPK:
        return open_mode(c, state, "audio: path speaker only\n", PRESET_SPK_OPEN);
    case AUDIO_PATH_SIMPLEX_MIC:
        return open_mode(c, state, "audio: path microphone only\n", PRESET_MIC_OPEN);
    case AUDIO_PATH_SILENT:
        return open_mode(c, state, "audio: path silent\n", PRESET_CLOSED);
    case AUDIO_PATH_BOTH_OPEN:
        return open_mode(c, state, "audio: path both open\n", PRESET_BOTH_OPEN);
    case AUDIO_PATH_TONE_HOLD:
        wake_codec(c);
        c->hold_tone = AUDIO_PATH_TONE_HOLD;
        return c->state;
    case AUDIO_PATH_TEST_HOLD:
        wake_codec(c);
        apply_preset(c, PRESET_MIC_OPEN);
        c->hold_test = AUDIO_PATH_TEST_HOLD;
        return c->state;
    case AUDIO_PATH_RELEASE:
        if (c->state == AUDIO_PATH_IDLE) {
            apply_preset(c, PRESET_CLOSED);
            sleep_codec(c);
        }
        c->hold_tone = AUDIO_PATH_RELEASE;
        c->hold_test = AUDIO_PATH_RELEASE;
        return c->state;
    default:
        return c->state;
    }
}
