/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Tone synthesiser. The expected values come from an independent model of the envelope and table lookup. */
#include "audio/tone_voice.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#include "audio/audio_dsp.h"
#include "test.h"

static void test_table_is_the_rounded_cosine(void)
{
    for (unsigned i = 0; i < TONE_COS_POINTS; ++i)
        CHECK_EQ_INT((int)lround(32767.0 * cos(2.0 * M_PI * (double)i / 128.0)), tone_cos_q15(i));
    CHECK_EQ_INT(0, tone_cos_q15(TONE_COS_POINTS));
}

static int32_t unit(unsigned ramp)
{
    return (int32_t)(0x80000000u / ramp);
}

static int32_t ramped(int32_t s, unsigned ramp, unsigned steps)
{
    return audio_dsp_mulshift(s, (int32_t)((uint32_t)unit(ramp) * steps), 31);
}

static int32_t gained(int32_t s, unsigned db)
{
    return audio_dsp_mulshift(s, audio_dsp_gain_q31(db), 31);
}

static int32_t cos31(unsigned cell)
{
    return (int32_t)((uint32_t)(uint16_t)tone_cos_q15(cell) << 16);
}

/* One step, 1000 Hz, 0 dB, 10 ms at 8 kHz: phase advances 4000 = 16 cells per sample. */
static void test_single_step_envelope(void)
{
    struct tone_voices t;
    tone_voices_init(&t);
    struct audio_tone_note n = {1000, 0, 10};
    tone_voices_start(&t, TONE_SLOT_LOCAL, &n, 1);
    CHECK(t.local_active);
    CHECK(tone_voices_playing(&t, TONE_SLOT_LOCAL));
    CHECK(!tone_voices_playing(&t, TONE_SLOT_REMOTE));

    struct audio_tone_mix mix;
    const unsigned total = 80;           /* duration * rate */
    for (unsigned k = 0; k <= total; ++k) {
        tone_voices_step(&t, &mix);
        CHECK(mix.local_active);
        CHECK(!mix.remote_active);
        CHECK_EQ_INT(0, mix.remote);
        int32_t base = cos31((16u * k) % 128u);
        int32_t want;
        if (k == 0)
            want = 0;                                    /* fade-in starts at zero */
        else if (k < 40)
            want = ramped(gained(base, 0), 40, k);
        else if (k == 40)
            want = gained(base, 0);                      /* ramp boundary: neither fade */
        else
            want = ramped(gained(base, 0), 40, total - k);   /* fade-out down to silence at the end */
        CHECK_EQ_INT(want, mix.local);
        if (mix.local != want)
            break;
    }
    /* one more call finds no step left: the voice ends with silence, the mirror lags one tick */
    tone_voices_step(&t, &mix);
    CHECK_EQ_INT(0, mix.local);
    CHECK(mix.local_active);
    CHECK(!tone_voices_playing(&t, TONE_SLOT_LOCAL));
    tone_voices_step(&t, &mix);
    CHECK(!mix.local_active);
    CHECK_EQ_INT(0, mix.local);
}

static void test_duration_is_samples_plus_one_at_other_rates(void)
{
    static const unsigned rates[] = {8, 12, 16, 24};
    for (unsigned r = 0; r < 4; ++r) {
        struct tone_voices t;
        tone_voices_init(&t);
        t.rate_khz = (uint8_t)rates[r];
        struct audio_tone_note n = {1000, 10, 20};
        tone_voices_start(&t, TONE_SLOT_REMOTE, &n, 1);
        struct audio_tone_mix mix;
        unsigned calls = 0;
        while (tone_voices_playing(&t, TONE_SLOT_REMOTE) && calls < 5000) {
            tone_voices_step(&t, &mix);
            ++calls;
        }
        /* duration * rate + 1 sounding samples, then the call that finds the sequence finished */
        CHECK_EQ_INT(20u * rates[r] + 2u, calls);
        CHECK_EQ_INT(0, mix.remote);
    }
}

static void test_phase_step_and_stale_first_cell(void)
{
    struct tone_voices t;
    tone_voices_init(&t);
    t.rate_khz = 16;
    struct audio_tone_note n = {1000, 0, 50};
    tone_voices_start(&t, TONE_SLOT_LOCAL, &n, 1);
    struct audio_tone_mix mix;
    tone_voices_step(&t, &mix);
    CHECK_EQ_INT(2000, t.voice[0].phase_step);           /* 1000 * 32 / 16 */
    CHECK_EQ_INT(2000, t.voice[0].phase);
    CHECK_EQ_INT(80, t.voice[0].ramp);                   /* 5 ms at 16 kHz */
    CHECK_EQ_INT(0, (long long)t.voice[0].cell);         /* first sample used the stale position */
    tone_voices_step(&t, &mix);
    CHECK_EQ_INT(8, (long long)t.voice[0].cell);         /* 2000 / 250 */
}

static void test_pause_and_chaining(void)
{
    struct tone_voices t;
    tone_voices_init(&t);
    /* tone, tone, pause, tone: no fade between the first two steps, silence at their seam,
     * fade-in again after the pause */
    struct audio_tone_note seq[] = {{1000, 0, 10}, {2000, 0, 10}, {0, 99, 10}, {1000, 0, 10}};
    tone_voices_start(&t, TONE_SLOT_LOCAL, seq, 4);
    struct audio_tone_mix mix;
    int32_t out[4 * 81 + 8];
    unsigned n = 0;
    while (tone_voices_playing(&t, TONE_SLOT_LOCAL) && n < sizeof out / sizeof out[0]) {
        tone_voices_step(&t, &mix);
        out[n++] = mix.local;
    }
    CHECK_EQ_INT(4u * 81u + 1u, n);
    /* step 1 (samples 0..80): the last 40 samples are muted by the fade-out counter being 0
     * because the next step continues the tone */
    CHECK_EQ_INT(0, out[41]);
    CHECK_EQ_INT(0, out[80]);
    /* step 2 starts at sample 81 without a fade-in: the very first sample is audible */
    CHECK(out[81] != 0);
    /* the pause: a 99 dB attenuation leaves at most a rounding residue */
    for (unsigned i = 2 * 81; i < 3 * 81; ++i)
        CHECK(abs(out[i]) < 40000);
    /* step 4 follows a pause: fade-in from zero */
    CHECK_EQ_INT(0, out[3 * 81]);
    CHECK(out[3 * 81 + 20] != 0);
}

static int32_t oracle_interp(unsigned cell, unsigned frac)
{
    int32_t v = cos31(cell);
    if (frac == 0)
        return v;
    int64_t diff = (int64_t)cos31(cell + 1) - v;
    return v + (int32_t)(diff * (int64_t)frac / 250);
}

/* A default voice interpolates without overflow on the steep parts of the cosine, where a 32-bit product of the cell
 * difference and frac would wrap once frac passes about 20. */
static void test_interpolation_does_not_overflow(void)
{
    struct tone_voices t;
    tone_voices_init(&t);
    struct audio_tone_note n = {100, 0, 100};
    tone_voices_start(&t, TONE_SLOT_LOCAL, &n, 1);
    struct audio_tone_mix m;
    unsigned steep = 0;
    for (unsigned k = 0; k < 400; ++k) {
        tone_voices_step(&t, &m);
        if (k < 40)
            continue;                    /* fade-in */
        unsigned phase = (k * 400u) % 32000u;
        unsigned cell = phase / 250u, frac = phase % 250u;
        CHECK_EQ_INT(gained(oracle_interp(cell, frac), 0), m.local);
        int64_t diff = (int64_t)cos31(cell + 1) - cos31(cell);
        steep += diff * (int64_t)frac != (int64_t)(int32_t)(uint32_t)((uint64_t)diff * frac);
    }
    CHECK(steep > 0);                    /* the walk does visit positions where a 32-bit product would wrap */
}

/* The interpolation is computed in 32 bits. It must equal the 64-bit division of the oracle
 * at every table position: a rate of 32 "kHz" makes a 1 Hz tone advance one phase unit per sample, so 32000 samples
 * between the fades visit every (cell, frac) pair once. */
static void test_exact_interpolation_every_phase(void)
{
    struct tone_voices t;
    tone_voices_init(&t);
    t.rate_khz = 32;
    struct audio_tone_note n = {1, 0, 1100};
    tone_voices_start(&t, TONE_SLOT_LOCAL, &n, 1);
    struct audio_tone_mix m;
    unsigned checked = 0;
    for (unsigned k = 0; k < 32200u; ++k) {
        tone_voices_step(&t, &m);
        if (k < 200)
            continue;                    /* fade-in */
        unsigned phase = k % 32000u;
        CHECK_EQ_INT(gained(oracle_interp(phase / 250u, phase % 250u), 0), m.local);
        ++checked;
    }
    CHECK_EQ_INT(32000, checked);
}

/* The cell is computed with a multiply instead of a divide; it must equal the division for every phase it can see. */
static void test_phase_cell_matches_the_division(void)
{
    for (uint32_t phase = 0; phase < 32768u; ++phase) {
        if (tone_phase_cell(phase) != phase / 250u) {
            CHECK_EQ_INT((int)(phase / 250u), (int)tone_phase_cell(phase));
            return;
        }
    }
}

/* A phase step above one period (15 kHz at 8 kHz: 60000 units per sample) makes the sum pass two periods; the wrap must
 * still be the remainder of the division. */
static void test_phase_wrap_over_two_periods(void)
{
    struct tone_voices t;
    tone_voices_init(&t);
    struct audio_tone_note n = {15000, 0, 50};
    tone_voices_start(&t, TONE_SLOT_LOCAL, &n, 1);
    struct audio_tone_mix m;
    const uint32_t step = (15000u << 5) / 8u;
    uint32_t phase = 0;
    unsigned wrapped_twice = 0;
    for (unsigned k = 0; k < 400u; ++k) {
        tone_voices_step(&t, &m);
        if (k >= 40u && k < 360u)        /* between the 5 ms fades */
            CHECK_EQ_INT(gained(oracle_interp(phase / 250u, phase % 250u), 0), m.local);
        const uint32_t next = (phase + step) & 0xffffu;
        wrapped_twice += next >= 64000u;
        phase = next % 32000u;
    }
    CHECK(wrapped_twice > 0);
}

static void test_remote_voice_is_independent(void)
{
    struct tone_voices t;
    tone_voices_init(&t);
    struct audio_tone_note n = {1000, 0, 5};
    tone_voices_start(&t, TONE_SLOT_REMOTE, &n, 1);
    struct audio_tone_mix mix;
    tone_voices_step(&t, &mix);
    CHECK(!mix.local_active);
    CHECK(mix.remote_active);
    tone_voices_step(&t, &mix);
    CHECK_EQ_INT(0, mix.local);
    CHECK(mix.remote != 0);
    tone_voices_stop(&t, TONE_SLOT_REMOTE);
    CHECK(!t.remote_active);
    tone_voices_step(&t, &mix);
    CHECK(!mix.remote_active);
    CHECK_EQ_INT(0, mix.remote);
    CHECK(!tone_voices_playing(&t, TONE_SLOT_REMOTE));
}

static void test_restart_and_bad_arguments(void)
{
    struct tone_voices t;
    tone_voices_init(&t);
    struct audio_tone_note many[20];
    for (unsigned i = 0; i < 20; ++i) {
        many[i].freq_hz = (uint16_t)(500 + i);
        many[i].level_db = 20;
        many[i].duration_ms = 1;
    }
    tone_voices_start(&t, TONE_SLOT_LOCAL, many, 20);
    CHECK_EQ_INT(TONE_VOICE_STEPS_MAX, t.voice[0].count);
    tone_voices_start(&t, 7, many, 3);              /* ignored */
    tone_voices_stop(&t, 9);
    tone_voices_limit(&t, 5, 10);
    tone_voices_hold(&t, 5, true);
    CHECK(!tone_voices_playing(&t, 5));
    struct audio_tone_mix mix;
    unsigned calls = 0;
    while (tone_voices_playing(&t, TONE_SLOT_LOCAL) && calls < 2000) {
        tone_voices_step(&t, &mix);
        ++calls;
    }
    CHECK_EQ_INT(16u * 9u + 1u, calls);               /* 16 steps of (1 ms * 8 + 1 setup) samples, plus the final call */

    /* an empty sequence ends at once */
    tone_voices_start(&t, TONE_SLOT_LOCAL, many, 0);
    tone_voices_step(&t, &mix);
    CHECK(!tone_voices_playing(&t, TONE_SLOT_LOCAL));

    /* a zero rate does not divide by zero */
    t.rate_khz = 0;
    tone_voices_start(&t, TONE_SLOT_LOCAL, many, 1);
    tone_voices_step(&t, &mix);
    CHECK(tone_voices_playing(&t, TONE_SLOT_LOCAL));
}

static void test_limit_and_release(void)
{
    struct tone_voices t;
    tone_voices_init(&t);
    struct audio_tone_note n = {800, 0, 500};
    tone_voices_start(&t, TONE_SLOT_LOCAL, &n, 1);
    struct audio_tone_mix mix;
    for (int k = 0; k < 100; ++k)
        tone_voices_step(&t, &mix);
    uint32_t before = t.voice[0].remaining;
    CHECK(before > 80);
    tone_voices_limit(&t, TONE_SLOT_LOCAL, 10);
    CHECK_EQ_INT(80, (long long)t.voice[0].remaining);
    tone_voices_limit(&t, TONE_SLOT_LOCAL, 20);        /* never lengthens */
    CHECK_EQ_INT(80, (long long)t.voice[0].remaining);

    tone_voices_release(&t, TONE_SLOT_LOCAL, 10);
    /* fade over the 5 ms ramp (40 samples), then silence until the end */
    int32_t prev_abs = 0;
    int calls = 0;
    int last_nonzero = -1;
    while (tone_voices_playing(&t, TONE_SLOT_LOCAL) && calls < 500) {
        tone_voices_step(&t, &mix);
        if (mix.local != 0)
            last_nonzero = calls;
        ++calls;
    }
    CHECK_EQ_INT(80 + 1, calls);
    CHECK(last_nonzero >= 0 && last_nonzero < 40);
    (void)prev_abs;

    /* clearing the hold flag restarts the fade-in */
    tone_voices_start(&t, TONE_SLOT_LOCAL, &n, 1);
    tone_voices_hold(&t, TONE_SLOT_LOCAL, true);
    tone_voices_hold(&t, TONE_SLOT_LOCAL, false);
    CHECK(!t.voice[0].hold);
}

static void test_count_is_clamped(void)
{
    struct tone_voices t;
    tone_voices_init(&t);
    struct audio_tone_note n[TONE_VOICE_STEPS_MAX] = {{800, 0, 5}, {0, 0, 3}};
    tone_voices_start(&t, TONE_SLOT_REMOTE, n, 40);   /* above 16 steps: clamped */
    CHECK_EQ_INT(TONE_VOICE_STEPS_MAX, t.voice[TONE_SLOT_REMOTE].count);
    CHECK(tone_voices_playing(&t, TONE_SLOT_REMOTE));
    CHECK(!tone_voices_playing(&t, TONE_SLOT_LOCAL));
}

int main(void)
{
    RUN(test_table_is_the_rounded_cosine);
    RUN(test_phase_cell_matches_the_division);
    RUN(test_phase_wrap_over_two_periods);
    RUN(test_single_step_envelope);
    RUN(test_duration_is_samples_plus_one_at_other_rates);
    RUN(test_phase_step_and_stale_first_cell);
    RUN(test_pause_and_chaining);
    RUN(test_interpolation_does_not_overflow);
    RUN(test_exact_interpolation_every_phase);
    RUN(test_remote_voice_is_independent);
    RUN(test_restart_and_bad_arguments);
    RUN(test_limit_and_release);
    RUN(test_count_is_clamped);
    return test_report("tone_voice");
}
