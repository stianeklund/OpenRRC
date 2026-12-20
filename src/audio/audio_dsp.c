/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "audio_dsp.h"

#include <string.h>

/* Entry i = round(2^31 * 10^(-i/20)); entry 0 is limited to INT32_MAX. */
static const int32_t GAIN_Q31[AUDIO_DSP_GAIN_DB_MAX + 1] = {
    2147483647, 1913946816, 1705806895, 1520301996, 1354970580, 1207618800,
    1076291389, 959245710, 854928639, 761955951, 679093957, 605243126,
    539423504, 480761704, 428479319, 381882595, 340353221, 303340128,
    270352174, 240951628, 214748365, 191394682, 170580690, 152030200,
    135497058, 120761880, 107629139, 95924571, 85492864, 76195595,
    67909396, 60524313, 53942350, 48076170, 42847932, 38188260,
    34035322, 30334013, 27035217, 24095163, 21474836, 19139468,
    17058069, 15203020, 13549706, 12076188, 10762914, 9592457,
    8549286, 7619560, 6790940, 6052431, 5394235, 4807617,
    4284793, 3818826, 3403532, 3033401, 2703522, 2409516,
    2147484, 1913947, 1705807, 1520302, 1354971, 1207619,
    1076291, 959246, 854929, 761956, 679094, 605243,
    539424, 480762, 428479, 381883, 340353, 303340,
    270352, 240952, 214748, 191395, 170581, 152030,
    135497, 120762, 107629, 95925, 85493, 76196,
    67909, 60524, 53942, 48076, 42848, 38188,
    34035, 30334, 27035, 24095, 21475,
};

int32_t audio_dsp_mulshift(int32_t a, int32_t b, unsigned shift)
{
    uint64_t product = (uint64_t)((int64_t)a * (int64_t)b);
    uint32_t round_bit = (uint32_t)((product >> (shift - 1)) & 1u);
    return (int32_t)((uint32_t)(product >> shift) + round_bit);
}

int32_t audio_dsp_gain_q31(unsigned db)
{
    return db <= AUDIO_DSP_GAIN_DB_MAX ? GAIN_Q31[db] : 0;
}

int32_t audio_dsp_scale_saturate(int32_t sample24, int32_t gain_q8)
{
    uint32_t scaled = (uint32_t)(gain_q8 / 256) * (uint32_t)sample24;
    const uint32_t overflow_bits = 0x7f800000u;
    bool negative = (scaled & 0x80000000u) != 0;

    if (!negative && (scaled & overflow_bits) != 0)
        return 0x7fffff00;
    if (negative && (scaled & overflow_bits) != overflow_bits)
        return INT32_MIN;
    return (int32_t)(scaled << 8);
}

/* ---- silence detector ---- */

enum {
    SILDET_HIGHPASS = 0x78bb00,   /* Q31 gain on x[n] - x[n-1] */
    SILDET_FEEDBACK = 0x717500,   /* Q31 gain on y[n-1] */
    SILDET_ATTACK_NEW = 0x10000000,
    SILDET_ATTACK_OLD = 0x6fffffff,
    SILDET_RELEASE_NEW = 0x20000,
    SILDET_RELEASE_OLD = 0x7ffdffff,
};
static const uint32_t SILDET_OVERFLOW_BITS = 0x7f800000u;
static const uint32_t LEVEL_OVERFLOW_BITS = 0xf8000000u;
static const int32_t LEVEL_MAX = 0x7ffffff0;

void audio_sildet_init(struct audio_sildet *s)
{
    memset(s, 0, sizeof *s);
}

void audio_sildet_set(struct audio_sildet *s, bool enabled, uint8_t threshold_db)
{
    s->enabled = enabled;
    s->threshold_db = threshold_db;
}

/* Returns |y| (wrapping for INT32_MIN). */
static int32_t sildet_highpass(struct audio_sildet *s, int32_t sample)
{
    int32_t rise = audio_dsp_mulshift(SILDET_HIGHPASS, sample, 31);
    int32_t fall = audio_dsp_mulshift(SILDET_HIGHPASS, s->x_prev, 31);
    int32_t feedback = audio_dsp_mulshift(SILDET_FEEDBACK, s->y, 31);
    int32_t y = (int32_t)((uint32_t)rise - (uint32_t)fall + (uint32_t)feedback);

    s->x_prev = sample;
    if (y >= 0) {
        if (((uint32_t)y & SILDET_OVERFLOW_BITS) != 0)
            y = INT32_MAX;
    } else if (((uint32_t)y & SILDET_OVERFLOW_BITS) != SILDET_OVERFLOW_BITS) {
        y = INT32_MIN;
    }
    s->y = y;
    return y >= 0 ? y : (int32_t)(0u - (uint32_t)y);
}

/* Threshold index relative to the table; indexes below the table start use
 * entry 0. */
static int32_t sildet_threshold(uint8_t db, unsigned offset)
{
    return audio_dsp_gain_q31(db >= offset ? db - offset : 0);
}

void audio_sildet_step(struct audio_sildet *s, int32_t sample)
{
    int32_t magnitude = sildet_highpass(s, sample);
    int32_t scaled = (int32_t)((uint32_t)magnitude << 4);
    int32_t smoothed_new, smoothed_old;

    s->abs_y = magnitude;

    if (s->level > scaled) {
        smoothed_new = audio_dsp_mulshift(SILDET_RELEASE_NEW, scaled, 31);
        smoothed_old = audio_dsp_mulshift(SILDET_RELEASE_OLD, s->level, 31);
    } else {
        smoothed_new = audio_dsp_mulshift(SILDET_ATTACK_NEW, scaled, 31);
        smoothed_old = audio_dsp_mulshift(SILDET_ATTACK_OLD, s->level, 31);
    }
    int32_t sum = (smoothed_old >> 4) + (smoothed_new >> 4);
    s->level = ((uint32_t)sum & LEVEL_OVERFLOW_BITS) != 0 ? LEVEL_MAX : (int32_t)((uint32_t)sum << 4);

    if (s->silent) {
        if (sildet_threshold(s->threshold_db, AUDIO_SILDET_HYSTERESIS_DB) < s->level)
            s->silent = false;
    } else if (sildet_threshold(s->threshold_db, 0) > s->level) {
        s->silent = true;
    }
}

/* ---- sample formats ---- */

enum audio_sample_format audio_dsp_format(int coding)
{
    unsigned index = (unsigned)(coding - 101);

    if (index > 12)
        return AUDIO_FORMAT_ALAW8;
    unsigned bit = 1u << index;
    if (bit & 0x492u)
        return AUDIO_FORMAT_L16;
    if (bit & 0x249u)
        return AUDIO_FORMAT_L12;
    if (bit & 0x1800u)
        return AUDIO_FORMAT_ADPCM4;
    return AUDIO_FORMAT_ALAW8;
}

unsigned audio_dsp_frames_per_packet(int coding, unsigned packet_ms, unsigned rate_khz, bool stereo)
{
    unsigned wanted = (packet_ms * rate_khz) & 0xffffu;
    unsigned limit;

    switch (audio_dsp_format(coding)) {
    case AUDIO_FORMAT_L16:
        limit = 80;
        break;
    case AUDIO_FORMAT_L12:
        limit = 106;
        break;
    case AUDIO_FORMAT_ADPCM4:
        limit = 320;
        break;
    default:
        limit = 160;
        break;
    }
    if (!stereo)
        limit *= 2;
    return wanted < limit ? wanted : limit;
}

uint8_t audio_alaw_encode(int32_t sample)
{
    static const int32_t SEGMENT_END[8] = {0x1f, 0x3f, 0x7f, 0xff, 0x1ff, 0x3ff, 0x7ff, 0xfff};
    int32_t s = sample >> 19;   /* signed 13-bit */
    unsigned mask = 0xd5;

    if (s < 0) {
        mask = 0x55;
        s = -s - 1;
    }
    unsigned segment = 0;
    while (segment < 8 && s > SEGMENT_END[segment])
        ++segment;
    if (segment == 8)
        return (uint8_t)(0x7f ^ mask);
    unsigned mantissa = segment < 2 ? ((unsigned)s >> 1) & 15u : ((unsigned)s >> segment) & 15u;
    return (uint8_t)(((segment << 4) | mantissa) ^ mask);
}

int16_t audio_alaw_decode(uint8_t code)
{
    unsigned a = code ^ 0x55u;
    unsigned magnitude = (a & 15u) << 4;
    unsigned segment = (a & 0x70u) >> 4;

    if (segment == 0)
        magnitude += 8;
    else if (segment == 1)
        magnitude += 0x108;
    else
        magnitude = (magnitude + 0x108) << (segment - 1);
    return (int16_t)((a & 0x80u) != 0 ? magnitude : 0u - magnitude);
}

void audio_l12_pack(uint8_t out[3], int32_t a, int32_t b)
{
    uint32_t ua = (uint32_t)a, ub = (uint32_t)b;

    out[0] = (uint8_t)(ua >> 24);
    out[1] = (uint8_t)(ub >> 24);
    out[2] = (uint8_t)(((ua >> 16) & 0xf0u) | ((ub >> 20) & 0x0fu));
}

void audio_l12_unpack(const uint8_t in[3], int32_t *a, int32_t *b)
{
    *a = (int32_t)(((uint32_t)in[0] << 24) | ((uint32_t)(in[2] & 0xf0u) << 16));
    *b = (int32_t)(((uint32_t)in[1] << 24) | ((uint32_t)(in[2] & 0x0fu) << 20));
}

void audio_l16_pack(uint8_t out[2], int32_t sample)
{
    uint32_t u = (uint32_t)sample >> 16;

    out[0] = (uint8_t)u;
    out[1] = (uint8_t)(u >> 8);
}

int32_t audio_l16_unpack(const uint8_t in[2])
{
    return (int32_t)((uint32_t)(in[0] | (in[1] << 8)) << 16);
}
