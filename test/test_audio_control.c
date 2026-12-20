/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../src/audio/audio_control.h"
#include "test.h"

#include <stdio.h>
#include <string.h>

/* ---- fixture ---- */

struct fake {
    char logs[1024];
    char events[1024];
    unsigned tone_starts[2];
    unsigned tone_stops[2];
    struct audio_tone_note started[2][AUDIO_TONE_NOTES_MAX];
    unsigned started_count[2];
    bool playing;
    uint16_t last_rate;
    uint8_t last_hpf;
    enum audio_codec_type last_type;
    bool last_bypass;
    bool install_ok;
};

static struct fake fk;
static struct audio_control ctl;
static struct audio_mixer_switches sw;
static struct i2s_audio_io io;
static struct audio_mixer mixer;
static struct audio_coding coding;
static struct rtp rtp;
static struct rtp_env env;

static void add(char *dst, size_t cap, const char *s)
{
    size_t n = strlen(dst);
    if (n + strlen(s) < cap)
        strcpy(dst + n, s);
}
static void ev(const char *s) { add(fk.events, sizeof fk.events, s); add(fk.events, sizeof fk.events, " "); }

static void h_log(void *c, uint8_t tag, const char *t) {
    (void)tag; (void)c; add(fk.logs, sizeof fk.logs, t); }
static void h_init(void *c, enum audio_codec_type t) { (void)c; fk.last_type = t; ev("init"); }
static void h_down(void *c, enum audio_codec_type t) { (void)c; fk.last_type = t; ev("down"); }
static void h_rate(void *c, enum audio_codec_type t, uint16_t hz)
{
    (void)c;
    fk.last_type = t;
    fk.last_rate = hz;
    ev("rate");
}
static void h_hpf(void *c, enum audio_codec_type t, uint8_t v)
{
    (void)c;
    fk.last_type = t;
    fk.last_hpf = v;
    ev("hpf");
}
static void h_bypass(void *c, enum audio_codec_type t, bool on) { (void)c; fk.last_type = t; fk.last_bypass = on; ev("bypass"); }
static void h_tone_start(void *c, unsigned v, const struct audio_tone_note *n, unsigned count)
{
    (void)c;
    ++fk.tone_starts[v];
    fk.started_count[v] = count;
    memcpy(fk.started[v], n, count * sizeof *n);
}
static void h_tone_stop(void *c, unsigned v) { (void)c; ++fk.tone_stops[v]; }
static bool h_tone_playing(void *c, unsigned v) { (void)c; return v == 0 && fk.playing; }

static bool i_pending(void *c) { (void)c; return false; }
static uint32_t i_rx(void *c) { (void)c; return 0; }
static void i_tx(void *c, uint32_t w) { (void)c; (void)w; }
static void i_end(void *c) { (void)c; }
static bool i_step(void *c, enum i2s_hw_step s)
{
    (void)c;
    if (s == I2S_STEP_MCLK_ON)
        ev("i2s-on");
    if (s == I2S_STEP_MCLK_OFF)
        ev("i2s-off");
    return s != I2S_STEP_INSTALL_ISR || fk.install_ok;
}

static void setup_with(bool control_panel, uint8_t board_rev)
{
    struct audio_control_hal hal = {NULL, h_log, h_init, h_down, h_rate, h_hpf, h_bypass,
                                    h_tone_start, h_tone_stop, h_tone_playing, NULL};
    struct i2s_audio_hal ihal = {NULL, i_pending, i_rx, i_tx, i_end, i_step};
    struct audio_mixer_hal mh = {0};
    struct audio_control_settings st = {0};

    memset(&fk, 0, sizeof fk);
    fk.install_ok = true;
    memset(&env, 0, sizeof env);
    memset(&coding, 0, sizeof coding);
    rtp_init(&rtp, &(struct rtp_hal){0}, &env);
    audio_mixer_init(&mixer, &mh, &rtp, &coding);
    i2s_audio_init(&io, &ihal, &mixer);
    st.control_panel = control_panel;
    st.board_revision = board_rev;
    st.default_mic_volume = 2;
    st.default_spk_volume = 5;
    memset(&sw, 0, sizeof sw);
    audio_control_init(&ctl, &hal, &st, &sw, &io);
}

static void setup(void) { setup_with(true, 5); }

/* ---- tables ---- */

static void tone_table_indices(void)
{
    unsigned count;
    for (unsigned t = 0; t < AUDIO_TONE_COUNT; ++t) {
        count = 0;
        CHECK(audio_tone_table(t, &count) != NULL);
        CHECK(count > 0);
    }
    CHECK(audio_tone_table(8, &count) == NULL);
}

static void volume_db_steps(void)
{
    static const int mic[4] = {-12, -6, 0, 6};
    static const int spk[8] = {-15, -12, -9, -6, -3, 0, 3, 6};
    char want[64];
    for (uint8_t i = 0; i < 4; ++i) {
        setup();
        audio_control_mic_volume(&ctl, i);
        snprintf(want, sizeof want, "audio: mic level %d dB\n", mic[i]);
        CHECK_EQ_STR(want, fk.logs);
    }
    for (uint8_t i = 0; i < 8; ++i) {
        setup();
        audio_control_spk_volume(&ctl, i, false);
        snprintf(want, sizeof want, "audio: speaker level %d dB\n", spk[i]);
        CHECK_EQ_STR(want, fk.logs);
    }
}

/* ---- volumes ---- */

static void mic_volume_commands(void)
{
    setup();
    CHECK_EQ_INT(0, ctl.mic_index);
    CHECK_EQ_INT(1, audio_control_mic_volume(&ctl, AUDIO_VOLUME_UP));
    CHECK_EQ_INT(3, audio_control_mic_volume(&ctl, 3));
    CHECK_EQ_INT(3, audio_control_mic_volume(&ctl, AUDIO_VOLUME_UP));      /* stays at the top */
    CHECK_EQ_INT(0, audio_control_mic_volume(&ctl, AUDIO_VOLUME_CYCLE));   /* wraps */
    CHECK_EQ_INT(1, audio_control_mic_volume(&ctl, AUDIO_VOLUME_CYCLE));
    CHECK_EQ_INT(0, audio_control_mic_volume(&ctl, AUDIO_VOLUME_DOWN));
    CHECK_EQ_INT(0, audio_control_mic_volume(&ctl, AUDIO_VOLUME_DOWN));    /* stays at 0 */
    CHECK_EQ_INT(3, audio_control_mic_volume(&ctl, 200));                  /* clamped */
    CHECK_EQ_INT(3, audio_control_mic_volume(&ctl, 0xf3));
}

static void spk_volume_commands(void)
{
    setup();
    CHECK_EQ_INT(7, audio_control_spk_volume(&ctl, 9, false));
    CHECK_EQ_INT(7, audio_control_spk_volume(&ctl, AUDIO_VOLUME_UP, false));
    CHECK_EQ_INT(0, audio_control_spk_volume(&ctl, AUDIO_VOLUME_CYCLE, false));
    CHECK_EQ_INT(4, audio_control_spk_volume(&ctl, 4, false));
    CHECK_EQ_INT(3, audio_control_spk_volume(&ctl, AUDIO_VOLUME_DOWN, false));
}

static void gain_values(void)
{
    setup();
    audio_control_mic_volume(&ctl, 0);   /* -12 dB: a = 18 */
    CHECK_EQ_INT(audio_dsp_gain_q31(12), ctl.mic_gain.factor_q31);
    CHECK(!ctl.mic_gain.plus6db);
    audio_control_mic_volume(&ctl, 2);   /* 0 dB: a = 6 */
    CHECK_EQ_INT(INT32_MAX, ctl.mic_gain.factor_q31);
    CHECK(!ctl.mic_gain.plus6db);
    audio_control_mic_volume(&ctl, 3);   /* +6 dB: a = 0 */
    CHECK_EQ_INT(INT32_MAX, ctl.mic_gain.factor_q31);
    CHECK(ctl.mic_gain.plus6db);
    audio_control_spk_volume(&ctl, 6, false);   /* +3 dB: a = 3 */
    CHECK_EQ_INT(audio_dsp_gain_q31(3), ctl.spk_gain.factor_q31);
    CHECK(ctl.spk_gain.plus6db);
    audio_control_spk_volume(&ctl, 0, false);   /* -15 dB: a = 21 */
    CHECK_EQ_INT(audio_dsp_gain_q31(15), ctl.spk_gain.factor_q31);
    CHECK(!ctl.spk_gain.plus6db);
}

static void volume_logs(void)
{
    setup();
    audio_control_mic_volume(&ctl, 0);
    audio_control_spk_volume(&ctl, 6, false);
    /* OpenRRC wording, not v2.95 */
    CHECK_EQ_STR("audio: mic level -12 dB\naudio: speaker level 3 dB\n", fk.logs);
}

static void spk_feedback_tone(void)
{
    setup();
    audio_control_spk_volume(&ctl, 2, true);   /* -9 dB: tone 1 */
    CHECK_EQ_INT(1, ctl.tone.index);
    CHECK_EQ_INT(1000, fk.started[0][0].freq_hz);
    CHECK_EQ_INT(0, ctl.tone.countdown);
    CHECK_EQ_INT(0, ctl.tone.repeat);
    audio_control_spk_volume(&ctl, 5, true);   /* 0 dB: tone 2 */
    CHECK_EQ_INT(2, ctl.tone.index);
    CHECK_EQ_INT(2000, fk.started[0][0].freq_hz);
    CHECK_EQ_INT(2u, fk.tone_starts[0]);
    audio_control_spk_volume(&ctl, 1, false);  /* no feedback */
    CHECK_EQ_INT(2u, fk.tone_starts[0]);
}

/* ---- tones ---- */

static void tone_is_gated_by_settings(void)
{
    setup_with(false, 5);
    audio_control_tone_play(&ctl, 1, 7, 1490, 3);
    CHECK_EQ_INT(0, fk.tone_starts[0]);
    CHECK_EQ_INT(AUDIO_TONE_NONE, ctl.tone.index);
    CHECK_EQ_STR("", fk.events);

    setup();
    ctl.settings.disable_tones = true;
    audio_control_tone_play(&ctl, 1, 7, 1490, 3);
    CHECK_EQ_INT(0, fk.tone_starts[0]);

    ctl.settings.disable_tones = false;
    audio_control_tone_play(&ctl, 1, 8, 1490, 3);   /* no such tone */
    CHECK_EQ_INT(0, fk.tone_starts[0]);
}

static void tone_modes_start_voices(void)
{
    setup();
    audio_control_tone_play(&ctl, 1, 7, 1490, 3);
    CHECK_EQ_INT(1u, fk.tone_starts[0]);
    CHECK_EQ_INT(0u, fk.tone_starts[1]);
    CHECK_EQ_INT(3, fk.started_count[0]);
    CHECK_EQ_INT(AUDIO_PATH_TONE_HOLD, ctl.hold_tone);   /* the codec is powered for a local tone */
    CHECK_EQ_INT(149, ctl.tone.countdown);
    CHECK_EQ_INT(1490, ctl.tone.duration_ms);
    CHECK_EQ_INT(3, ctl.tone.repeat);

    setup();
    audio_control_tone_play(&ctl, 2, 3, 100, 1);
    CHECK_EQ_INT(0u, fk.tone_starts[0]);
    CHECK_EQ_INT(1u, fk.tone_starts[1]);
    CHECK_EQ_INT(AUDIO_PATH_RELEASE, ctl.hold_tone);

    setup();
    audio_control_tone_play(&ctl, 3, 3, 100, 1);
    CHECK_EQ_INT(1u, fk.tone_starts[0]);
    CHECK_EQ_INT(1u, fk.tone_starts[1]);

    setup();
    audio_control_tone_play(&ctl, 0, 3, 100, 1);   /* stored, no voice */
    CHECK_EQ_INT(0u, fk.tone_starts[0] + fk.tone_starts[1]);
    CHECK_EQ_INT(3, ctl.tone.index);
}

static void tone_level_override(void)
{
    setup();
    ctl.settings.tone_db = 12;
    audio_control_tone_play(&ctl, 1, 4, 5000, 6);
    CHECK_EQ_INT(13, fk.started_count[0]);
    for (unsigned i = 0; i < 13; ++i) {
        unsigned silent = (i & 1u) != 0;
        CHECK_EQ_INT(silent ? 99 : 12, fk.started[0][i].level_db);   /* pauses keep level 99 */
    }
    CHECK_EQ_INT(1000, fk.started[0][0].freq_hz);

    ctl.settings.tone_db = 0;
    audio_control_tone_play(&ctl, 1, 4, 5000, 6);
    CHECK_EQ_INT(30, fk.started[0][0].level_db);
}

static void tone_debug_logs(void)
{
    setup();
    audio_control_tone_play(&ctl, 1, 5, 500, 1);
    CHECK_EQ_STR("", fk.logs);
    ctl.settings.debug_level = 2;
    audio_control_tone_play(&ctl, 1, 5, 500, 1);
    ctl.settings.debug_level = 3;
    audio_control_tone_stop(&ctl, false);
    CHECK_EQ_STR("audio: tone 5 started\naudio: tone stopped\n", fk.logs);   /* OpenRRC wording, not v2.95 */
    ctl.settings.debug_level = 4;
    fk.logs[0] = 0;
    audio_control_tone_stop(&ctl, false);
    CHECK_EQ_STR("", fk.logs);   /* "tone stopped" only at level 3 exactly */
}

static void tone_repeat_counts_plays(void)
{
    setup();
    fk.playing = true;
    audio_control_tone_play(&ctl, 1, 3, 50, 3);   /* 5 ticks per play, 3 plays */
    CHECK_EQ_INT(1u, fk.tone_starts[0]);
    for (int i = 0; i < 4; ++i)
        audio_control_tone_tick(&ctl);
    CHECK_EQ_INT(1u, fk.tone_starts[0]);
    audio_control_tone_tick(&ctl);               /* 5th tick: replay, repeat 3 -> 2 */
    CHECK_EQ_INT(2u, fk.tone_starts[0]);
    CHECK_EQ_INT(2, ctl.tone.repeat);
    CHECK_EQ_INT(5, ctl.tone.countdown);
    for (int i = 0; i < 5; ++i)
        audio_control_tone_tick(&ctl);
    CHECK_EQ_INT(3u, fk.tone_starts[0]);         /* third play, repeat 1 */
    CHECK_EQ_INT(1, ctl.tone.repeat);
    for (int i = 0; i < 10; ++i)
        audio_control_tone_tick(&ctl);
    CHECK_EQ_INT(3u, fk.tone_starts[0]);         /* no fourth play */
    CHECK_EQ_INT(3, ctl.tone.index);             /* still running while voice 0 plays */
    CHECK_EQ_INT(0u, fk.tone_stops[0]);

    fk.playing = false;
    audio_control_tone_tick(&ctl);
    CHECK_EQ_INT(AUDIO_TONE_NONE, ctl.tone.index);
    CHECK_EQ_INT(1u, fk.tone_stops[0]);
    CHECK_EQ_INT(1u, fk.tone_stops[1]);
    CHECK_EQ_INT(AUDIO_PATH_RELEASE, ctl.hold_tone);
}

static void tone_repeat_zero_is_forever(void)
{
    setup();
    fk.playing = true;
    audio_control_tone_play(&ctl, 1, 3, 20, 0);
    for (int i = 0; i < 40; ++i)
        audio_control_tone_tick(&ctl);
    CHECK_EQ_INT(21u, fk.tone_starts[0]);
    CHECK_EQ_INT(0, ctl.tone.repeat);
}

static void tone_ending_early_keeps_the_cadence(void)
{
    setup();
    fk.playing = true;
    audio_control_tone_play(&ctl, 1, 3, 100, 2);
    audio_control_tone_tick(&ctl);
    fk.playing = false;                          /* the notes ended, the period has not */
    audio_control_tone_tick(&ctl);
    CHECK_EQ_INT(3, ctl.tone.index);             /* kept: keep_index was set */
    CHECK_EQ_INT(1u, fk.tone_stops[0]);
    CHECK_EQ_INT(AUDIO_PATH_RELEASE, ctl.hold_tone);
    for (int i = 0; i < 7; ++i)
        audio_control_tone_tick(&ctl);
    CHECK_EQ_INT(1u, fk.tone_starts[0]);
    audio_control_tone_tick(&ctl);               /* period over (10 ticks in all): second play */
    CHECK_EQ_INT(2u, fk.tone_starts[0]);
}

static void tone_with_zero_duration_ends_with_voice(void)
{
    setup();
    fk.playing = true;
    audio_control_tone_play(&ctl, 1, 1, 0, 0);
    audio_control_tone_tick(&ctl);
    CHECK_EQ_INT(1, ctl.tone.index);
    fk.playing = false;
    audio_control_tone_tick(&ctl);
    CHECK_EQ_INT(AUDIO_TONE_NONE, ctl.tone.index);
    CHECK(!audio_control_tone_active(&ctl));
}

/* ---- audio mode ---- */

static void states_and_presets(void)
{
    static const struct {
        uint8_t state;
        const char *log;
        uint16_t spk, mic;
        bool duplex;
    } rows[] = {
        {AUDIO_PATH_DUPLEX, "audio: path duplex\n", 6, 6, true},
        {AUDIO_PATH_SIMPLEX_SPK, "audio: path speaker only\n", 0, 60, false},
        {AUDIO_PATH_SIMPLEX_MIC, "audio: path microphone only\n", 60, 0, false},
        {AUDIO_PATH_SILENT, "audio: path silent\n", 60, 60, false},
        {AUDIO_PATH_BOTH_OPEN, "audio: path both open\n", 0, 0, false},
    };

    for (unsigned i = 0; i < sizeof rows / sizeof rows[0]; ++i) {
        setup();
        audio_control_codec_detect(&ctl, 3);
        fk.logs[0] = 0;
        fk.events[0] = 0;
        CHECK_EQ_INT(rows[i].state, audio_control_set_path_state(&ctl, rows[i].state, 0));
        CHECK_EQ_STR(rows[i].log, fk.logs);
        CHECK_EQ_INT(rows[i].state, ctl.state);
        CHECK_EQ_INT(rows[i].spk, ctl.preset.spk_attenuation_db);
        CHECK_EQ_INT(rows[i].mic, ctl.preset.mic_attenuation_db);
        CHECK_EQ_INT(rows[i].duplex, ctl.preset.duplex);
        CHECK(sw.rx_to_dac && sw.tx_enabled);
        CHECK_EQ_STR("i2s-on init rate hpf ", fk.events);   /* i2s, codec init with rate and filter */
    }
}

static void idle_after_boot_restores_volumes(void)
{
    setup();
    audio_control_codec_detect(&ctl, 3);
    audio_control_set_path_state(&ctl, AUDIO_PATH_BOTH_OPEN, 1);
    CHECK_EQ_INT(1, ctl.path_source[0]);
    CHECK_EQ_INT(1, ctl.path_source[1]);
    audio_control_set_path_state(&ctl, AUDIO_PATH_DUPLEX, 2);
    CHECK_EQ_INT(2, ctl.path_source[0]);
    audio_control_set_path_state(&ctl, AUDIO_PATH_SILENT, 0);
    CHECK_EQ_INT(2, ctl.path_source[1]);   /* 0 leaves the selection alone */

    fk.logs[0] = 0;
    fk.events[0] = 0;
    CHECK_EQ_INT(0, audio_control_set_path_state(&ctl, AUDIO_PATH_IDLE, 1));
    CHECK(!sw.rx_to_dac && !sw.tx_enabled);
    CHECK_EQ_INT(60, ctl.preset.spk_attenuation_db);
    CHECK_EQ_STR("down i2s-off ", fk.events);
    CHECK_EQ_INT(2, ctl.mic_index);        /* default level restored (state was not IDLE) */
    CHECK_EQ_INT(0, ctl.spk_index);        /* the speaker level only when the state was "unset" */
    CHECK(strstr(fk.logs, "audio: path idle") != NULL);
    CHECK(strstr(fk.logs, "audio: mic level 0 dB") != NULL);
    CHECK(strstr(fk.logs, "audio: speaker level") == NULL);
}

static void idle_from_unset_restores_both(void)
{
    setup();
    audio_control_codec_detect(&ctl, 3);
    audio_control_set_path_state(&ctl, AUDIO_PATH_IDLE, 0);
    CHECK_EQ_INT(5, ctl.spk_index);
    CHECK_EQ_INT(2, ctl.mic_index);
    const char *s = strstr(fk.logs, "audio: speaker level");
    const char *m = strstr(fk.logs, "audio: mic level");
    CHECK(s != NULL && m != NULL && s < m);   /* speaker first */
    fk.logs[0] = 0;
    audio_control_set_path_state(&ctl, AUDIO_PATH_IDLE, 0);   /* already idle: nothing restored */
    CHECK(strstr(fk.logs, "audio: mic level") == NULL);
}

static void idle_keeps_codec_while_a_tone_runs(void)
{
    setup();
    audio_control_codec_detect(&ctl, 3);
    audio_control_set_path_state(&ctl, AUDIO_PATH_BOTH_OPEN, 1);
    audio_control_set_path_state(&ctl, AUDIO_PATH_TONE_HOLD, 0);
    CHECK_EQ_INT(AUDIO_PATH_BOTH_OPEN, ctl.state);   /* 5 does not change the mode */
    fk.events[0] = 0;
    audio_control_set_path_state(&ctl, AUDIO_PATH_IDLE, 1);
    CHECK_EQ_STR("", fk.events);                      /* codec and I2S stay on */
    audio_control_set_path_state(&ctl, AUDIO_PATH_RELEASE, 0);   /* the tone ends in IDLE: power down */
    CHECK_EQ_STR("down i2s-off ", fk.events);
    CHECK_EQ_INT(AUDIO_PATH_RELEASE, ctl.hold_tone);
    fk.events[0] = 0;
    audio_control_set_path_state(&ctl, AUDIO_PATH_RELEASE, 0);
    CHECK_EQ_STR("down i2s-off ", fk.events);          /* repeated release in IDLE repeats the shutdown */
}

static void release_in_an_open_mode_keeps_power(void)
{
    setup();
    audio_control_codec_detect(&ctl, 3);
    audio_control_set_path_state(&ctl, AUDIO_PATH_DUPLEX, 1);
    audio_control_set_path_state(&ctl, AUDIO_PATH_TONE_HOLD, 0);
    fk.events[0] = 0;
    CHECK_EQ_INT(AUDIO_PATH_DUPLEX, audio_control_set_path_state(&ctl, AUDIO_PATH_RELEASE, 0));
    CHECK_EQ_STR("", fk.events);
    CHECK_EQ_INT(AUDIO_PATH_DUPLEX, audio_control_set_path_state(&ctl, 9, 0));   /* unknown: unchanged */
}

static void test_hold_state(void)
{
    setup();
    audio_control_codec_detect(&ctl, 3);
    audio_control_set_path_state(&ctl, AUDIO_PATH_TEST_HOLD, 0);
    CHECK_EQ_INT(6, ctl.hold_test);
    CHECK_EQ_INT(60, ctl.preset.spk_attenuation_db);   /* preset 1: microphone path open */
    CHECK_EQ_INT(0, ctl.preset.mic_attenuation_db);
    audio_control_set_path_state(&ctl, AUDIO_PATH_SIMPLEX_MIC, 0);
    audio_control_set_path_state(&ctl, AUDIO_PATH_IDLE, 0);
    fk.events[0] = 0;
    audio_control_set_path_state(&ctl, AUDIO_PATH_IDLE, 0);
    CHECK_EQ_STR("", fk.events);   /* the test hold keeps the codec on */
}

/* ---- codec ---- */

static void codec_detect_by_board_revision(void)
{
    setup_with(true, 5);
    audio_control_codec_detect(&ctl, 7);
    CHECK_EQ_INT(AUDIO_CODEC_WM8510, ctl.codec_type);
    CHECK_EQ_INT(8000, ctl.codec_rate_hz);
    CHECK_EQ_INT(8, ctl.codec_rate_khz);
    CHECK_EQ_INT(7, ctl.codec_highpass);
    CHECK_EQ_STR("audio: codec WM8510\n", fk.logs);   /* OpenRRC wording, not v2.95 */

    setup_with(true, 6);
    audio_control_codec_detect(&ctl, 1);
    CHECK_EQ_INT(AUDIO_CODEC_WM8985, ctl.codec_type);
    CHECK_EQ_STR("audio: codec WM8985\n", fk.logs);   /* OpenRRC wording, not v2.95 */

    setup_with(true, 0);
    audio_control_codec_detect(&ctl, 1);
    CHECK_EQ_INT(AUDIO_CODEC_WM8510, ctl.codec_type);
}

static void codec_rate_and_shadow(void)
{
    setup_with(true, 6);
    audio_control_codec_detect(&ctl, 0);
    audio_control_set_codec_rate(&ctl, 16000);
    CHECK_EQ_INT(16000, fk.last_rate);
    CHECK_EQ_INT(AUDIO_CODEC_WM8985, fk.last_type);
    CHECK_EQ_INT(16, ctl.codec_rate_khz);
    audio_control_codec_detect(&ctl, 0);   /* detect takes the codec's remembered rate */
    CHECK_EQ_INT(16000, ctl.codec_rate_hz);
}

static void high_pass_shifts_at_12_khz(void)
{
    setup();
    audio_control_codec_detect(&ctl, 5);
    audio_control_set_codec_rate(&ctl, 8000);
    audio_control_apply_highpass(&ctl);
    CHECK_EQ_INT(5, fk.last_hpf);
    audio_control_set_codec_rate(&ctl, 12000);
    audio_control_apply_highpass(&ctl);
    CHECK_EQ_INT(3, fk.last_hpf);
    ctl.codec_highpass = 1;
    audio_control_apply_highpass(&ctl);
    CHECK_EQ_INT(1, fk.last_hpf);          /* values below 2 are kept */
    ctl.codec_highpass = 2;
    audio_control_apply_highpass(&ctl);
    CHECK_EQ_INT(0, fk.last_hpf);
    audio_control_set_codec_rate(&ctl, 16000);
    audio_control_apply_highpass(&ctl);
    CHECK_EQ_INT(2, fk.last_hpf);
}

/* The coding path compares the target with the rate the codec is
 * programmed to (power-up value 8000 Hz), so selecting an 8 kHz coding right after codec_detect writes no rate registers. */
static void audio_coding_skips_rate_the_codec_already_has(void)
{
    struct audio_coding ac;
    struct audio_coding_hal hal = {NULL, audio_control_coding_set_rate, audio_control_coding_apply_highpass,
                                   audio_control_coding_current_rate, NULL, NULL};

    setup();
    audio_control_codec_detect(&ctl, 4);
    hal.ctx = &ctl;
    audio_coding_init(&ac, &hal);
    fk.last_rate = 0;
    CHECK_EQ_INT(102, audio_coding_select(&ac, 2));
    CHECK_EQ_INT(0, fk.last_rate);
    CHECK_EQ_INT(8000, ctl.codec_rate_hz);
}

static void codec_before_detect_uses_wm8510(void)
{
    setup_with(true, 9);
    audio_control_set_codec_rate(&ctl, 24000);
    CHECK_EQ_INT(AUDIO_CODEC_WM8510, fk.last_type);
    audio_control_set_bypass(&ctl, true);
    CHECK(fk.last_bypass);
    audio_control_codec_power_down(&ctl);
    CHECK_EQ_INT(AUDIO_CODEC_WM8510, fk.last_type);
}

static void audio_coding_binding(void)
{
    struct audio_coding ac;
    struct audio_coding_hal hal = {NULL, audio_control_coding_set_rate, audio_control_coding_apply_highpass,
                                   audio_control_coding_current_rate, NULL, NULL};

    setup();
    audio_control_codec_detect(&ctl, 4);
    ctl.settings.high_filter = 4;
    hal.ctx = &ctl;
    audio_coding_init(&ac, &hal);
    CHECK_EQ_INT(111, audio_coding_select(&ac, 11));   /* 24 kHz */
    CHECK_EQ_INT(24000, fk.last_rate);
    CHECK_EQ_INT(24000, ctl.codec_rate_hz);
    CHECK_EQ_INT(4, fk.last_hpf);
    CHECK_EQ_INT(103, audio_coding_select(&ac, 3));    /* 12 kHz: filter shifted */
    CHECK_EQ_INT(2, fk.last_hpf);
}

/* The coding path uses the live HighFilter setting; only the codec init uses the copy taken at
 * codec_detect. */
static void coding_highpass_follows_live_setting(void)
{
    setup();
    audio_control_codec_detect(&ctl, 6);
    ctl.settings.high_filter = 3;
    audio_control_coding_apply_highpass(&ctl);
    CHECK_EQ_INT(3, fk.last_hpf);
    audio_control_apply_highpass(&ctl);
    CHECK_EQ_INT(6, fk.last_hpf);
}

int main(void)
{
    RUN(tone_table_indices);
    RUN(volume_db_steps);
    RUN(mic_volume_commands);
    RUN(spk_volume_commands);
    RUN(gain_values);
    RUN(volume_logs);
    RUN(spk_feedback_tone);
    RUN(tone_is_gated_by_settings);
    RUN(tone_modes_start_voices);
    RUN(tone_level_override);
    RUN(tone_debug_logs);
    RUN(tone_repeat_counts_plays);
    RUN(tone_repeat_zero_is_forever);
    RUN(tone_ending_early_keeps_the_cadence);
    RUN(tone_with_zero_duration_ends_with_voice);
    RUN(states_and_presets);
    RUN(idle_after_boot_restores_volumes);
    RUN(idle_from_unset_restores_both);
    RUN(idle_keeps_codec_while_a_tone_runs);
    RUN(release_in_an_open_mode_keeps_power);
    RUN(test_hold_state);
    RUN(codec_detect_by_board_revision);
    RUN(codec_rate_and_shadow);
    RUN(high_pass_shifts_at_12_khz);
    RUN(codec_before_detect_uses_wm8510);
    RUN(audio_coding_binding);
    RUN(audio_coding_skips_rate_the_codec_already_has);
    RUN(coding_highpass_follows_live_setting);
    return test_report("audio_control");
}
