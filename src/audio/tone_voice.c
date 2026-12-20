/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Tone synthesiser. */
#include "audio/tone_voice.h"

#include <string.h>

#include "audio/audio_dsp.h"

/* One period of a cosine sampled at 128 cells plus the closing point: round(32767 * cos(2 * pi * i / 128)).
 * test_tone_voice checks every entry against that formula. */
static const int16_t COS_Q15[TONE_COS_POINTS] = {
    32767,  32728,  32609,  32412,  32137,  31785,  31356,  30852,  30273,  29621,  28898,  28105,  27245,
    26319,  25329,  24279,  23170,  22005,  20787,  19519,  18204,  16846,  15446,  14010,  12539,  11039,
    9512,   7962,   6393,   4808,   3212,   1608,   0,      -1608,  -3212,  -4808,  -6393,  -7962,  -9512,
    -11039, -12539, -14010, -15446, -16846, -18204, -19519, -20787, -22005, -23170, -24279, -25329, -26319,
    -27245, -28105, -28898, -29621, -30273, -30852, -31356, -31785, -32137, -32412, -32609, -32728, -32767,
    -32728, -32609, -32412, -32137, -31785, -31356, -30852, -30273, -29621, -28898, -28105, -27245, -26319,
    -25329, -24279, -23170, -22005, -20787, -19519, -18204, -16846, -15446, -14010, -12539, -11039, -9512,
    -7962,  -6393,  -4808,  -3212,  -1608,  0,      1608,   3212,   4808,   6393,   7962,   9512,   11039,
    12539,  14010,  15446,  16846,  18204,  19519,  20787,  22005,  23170,  24279,  25329,  26319,  27245,
    28105,  28898,  29621,  30273,  30852,  31356,  31785,  32137,  32412,  32609,  32728,  32767};

int16_t tone_cos_q15(unsigned cell)
{
    return cell < TONE_COS_POINTS ? COS_Q15[cell] : 0;
}

/* phase / TONE_PHASE_PER_CELL as a multiply and a shift. With a constant divisor GCC at -Os still calls the library divide,
 * here twice per sample (quotient and remainder). Exact for every phase below 32768; phase stays below TONE_PHASE_PERIOD. */
enum { CELL_RECIP = 33555, CELL_RECIP_SHIFT = 23 };
_Static_assert(TONE_PHASE_PERIOD <= 32768, "the cell reciprocal is exact only below 32768");

uint32_t tone_phase_cell(uint32_t phase)
{
    return (phase * CELL_RECIP) >> CELL_RECIP_SHIFT;
}

static int32_t cos_q31(uint32_t cell)
{
    return (int32_t)((uint32_t)(uint16_t)COS_Q15[cell] << 16);
}

void tone_voices_init(struct tone_voices *t)
{
    memset(t, 0, sizeof *t);
    t->rate_khz = TONE_DEFAULT_RATE_KHZ;
}

static bool slot_ok(unsigned slot)
{
    return slot < TONE_SLOT_COUNT;
}

void tone_voices_start(struct tone_voices *t, unsigned slot, const struct audio_tone_note *notes, unsigned count)
{
    if (!slot_ok(slot))
        return;
    struct tone_voice *v = &t->voice[slot];
    if (count > TONE_VOICE_STEPS_MAX)
        count = TONE_VOICE_STEPS_MAX;
    for (unsigned i = 0; i < count; ++i) {
        v->level[i] = notes[i].level_db;
        v->freq_hz[i] = notes[i].freq_hz;
        v->duration_ms[i] = notes[i].duration_ms;
    }
    v->hold = false;
    v->index = 0;
    v->remaining = 0;
    v->count = (uint16_t)count;
    v->active = true;
    if (slot == TONE_SLOT_LOCAL)
        t->local_active = true;
    else
        t->remote_active = true;
}

void tone_voices_stop(struct tone_voices *t, unsigned slot)
{
    if (!slot_ok(slot))
        return;
    struct tone_voice *v = &t->voice[slot];
    v->count = 0;
    v->index = 0;
    v->remaining = 0;
    v->out = 0;
    v->active = false;
    if (slot == TONE_SLOT_LOCAL)
        t->local_active = false;
    else
        t->remote_active = false;
}

void tone_voices_limit(struct tone_voices *t, unsigned slot, uint16_t ms)
{
    if (!slot_ok(slot))
        return;
    uint32_t samples = (uint32_t)t->rate_khz * ms;
    if (t->voice[slot].remaining > samples)
        t->voice[slot].remaining = samples;
}

void tone_voices_hold(struct tone_voices *t, unsigned slot, bool hold)
{
    if (!slot_ok(slot))
        return;
    struct tone_voice *v = &t->voice[slot];
    v->hold = hold;
    if (hold)
        v->fade_out = v->ramp;
    else
        v->fade_in = v->ramp;
}

void tone_voices_release(struct tone_voices *t, unsigned slot, uint16_t ms)
{
    tone_voices_limit(t, slot, ms);
    tone_voices_hold(t, slot, true);
}

bool tone_voices_playing(const struct tone_voices *t, unsigned slot)
{
    return slot_ok(slot) && t->voice[slot].active;
}

/* diff * frac / TONE_PHASE_PER_CELL without overflow, truncated toward zero like a 64-bit division, where diff is the
 * Q31 difference of two neighbouring cells. The table is Q15 << 16, so diff = d * 2^16 with d the Q15 difference
 * (|d| <= 1608), and diff * frac / 250 = m * 2^15 / 125 with m = d * frac. With m = q * 125 + r (C division: r has the
 * sign of m), that is q * 2^15 + r * 2^15 / 125, every term inside 32 bits, and truncating the last term truncates the
 * sum. A 64-bit division would pull libgcc's __divdi3 into the image; test_tone_voice compares the two for every cell
 * and frac. */
static int32_t exact_step(uint32_t cell, uint32_t frac)
{
    enum { HALF_CELL = TONE_PHASE_PER_CELL / 2 };
    _Static_assert(TONE_PHASE_PER_CELL == 2 * HALF_CELL, "the split needs an even cell length");
    const int32_t m = ((int32_t)COS_Q15[cell + 1] - (int32_t)COS_Q15[cell]) * (int32_t)frac;
    const int32_t q = m / HALF_CELL;
    const int32_t r = m % HALF_CELL;
    return q * 32768 + (r * 32768) / HALF_CELL;
}

/* Table value at (cell, frac): linear interpolation between neighbouring cells, without overflow (exact_step). */
static int32_t interpolate(uint32_t cell, uint32_t frac)
{
    int32_t value = cos_q31(cell);
    if (frac == 0)
        return value;
    return (int32_t)((uint32_t)value + (uint32_t)exact_step(cell, frac));
}

static void begin_step(struct tone_voice *v, unsigned rate_khz)
{
    unsigned i = v->index;
    v->ramp = (uint8_t)(rate_khz * 5u);
    v->ramp_unit = (int32_t)(0x80000000u / v->ramp);   /* once per step: the fade samples need no division */
    v->phase_step = (uint16_t)(((uint32_t)v->freq_hz[i] << 5) / rate_khz);
    v->remaining = (uint32_t)v->duration_ms[i] * rate_khz;
    v->level_now = v->level[i];
    v->index = (uint16_t)(i + 1u);
    /* A step that continues a sounding step is not faded in; one after a pause or at the start is. */
    v->fade_in = (i != 0 && v->freq_hz[i - 1] != 0) ? 0 : v->ramp;
    /* Likewise the fade-out is only used before a pause or at the end of the sequence. */
    bool continues = (i + 1u != v->count) && v->freq_hz[i + 1] != 0;
    v->fade_out = continues ? 0 : v->ramp;
}

static int32_t apply_ramp(int32_t sample, int32_t unit, unsigned steps)
{
    return audio_dsp_mulshift(sample, (int32_t)((uint32_t)unit * steps), 31);
}

static void voice_step(struct tone_voice *v, unsigned rate_khz)
{
    if (v->remaining != 0) {
        v->cell = tone_phase_cell(v->phase);
        v->cell_frac = v->phase - v->cell * TONE_PHASE_PER_CELL;
        --v->remaining;
    } else {
        if (v->index >= v->count) {
            v->active = false;
            v->phase = 0;
            v->count = 0;
            v->index = 0;
            v->out = 0;
            return;
        }
        /* The first sample of a step reads the table position left by the previous sample. */
        begin_step(v, rate_khz);
    }

    int32_t sample = interpolate(v->cell, v->cell_frac);

    uint32_t next = (uint32_t)v->phase + v->phase_step;
    next &= 0xffffu;
    /* next % TONE_PHASE_PERIOD without a divide: next is below 65536, at most two periods over */
    if (next >= 2u * TONE_PHASE_PERIOD)
        next -= 2u * TONE_PHASE_PERIOD;
    else if (next >= TONE_PHASE_PERIOD)
        next -= TONE_PHASE_PERIOD;
    v->phase = (uint16_t)next;

    sample = audio_dsp_mulshift(sample, audio_dsp_gain_q31(v->level_now), 31);

    if (v->remaining >= v->ramp && !v->hold) {
        if (v->fade_in != 0) {
            sample = apply_ramp(sample, v->ramp_unit, (unsigned)(v->ramp - v->fade_in));
            --v->fade_in;
        }
    } else {
        unsigned left = 0;
        if (v->fade_out != 0)
            left = --v->fade_out;
        sample = apply_ramp(sample, v->ramp_unit, left);
    }
    v->out = sample;
}

void tone_voices_step(struct tone_voices *t, struct audio_tone_mix *out)
{
    unsigned khz = t->rate_khz != 0 ? t->rate_khz : TONE_DEFAULT_RATE_KHZ;
    struct tone_voice *local = &t->voice[TONE_SLOT_LOCAL];
    struct tone_voice *remote = &t->voice[TONE_SLOT_REMOTE];

    if (local->active)
        voice_step(local, khz);
    else
        t->local_active = false;

    bool remote_was_active = remote->active;
    if (remote_was_active)
        voice_step(remote, khz);
    else
        t->remote_active = false;

    out->local_active = t->local_active;
    out->local = local->out;
    out->remote_active = t->remote_active;
    out->remote = remote->out;
}
