/* SPDX-License-Identifier: GPL-3.0-or-later */
/* IMA ADPCM codec of the RRC-1258. */
#include "audio/adpcm.h"

static const uint16_t step_table[ADPCM_STEP_COUNT] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17,
    19, 21, 23, 25, 28, 31, 34, 37, 41, 45,
    50, 55, 60, 66, 73, 80, 88, 97, 107, 118,
    130, 143, 157, 173, 190, 209, 230, 253, 279, 307,
    337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358,
    5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
};

static const int8_t index_adjust[ADPCM_ADJUST_COUNT] = {
    -1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8,
};

static int32_t saturate16(int32_t v)
{
    if (v > 32767) {
        return 32767;
    }
    if (v < -32768) {
        return -32768;
    }
    return v;
}

static void advance_index(struct adpcm_state *s, uint8_t code)
{
    int32_t next = (int32_t)s->index + index_adjust[code];
    if (next < 0) {
        next = 0;
    } else if (next > ADPCM_INDEX_MAX) {
        next = ADPCM_INDEX_MAX;
    }
    s->index = (uint8_t)next;
}

void adpcm_init(struct adpcm_state *s)
{
    s->index = 0;
    s->predictor = 0;
}

void adpcm_set_state(struct adpcm_state *s, uint8_t index, int16_t predictor)
{
    s->index = index > ADPCM_INDEX_MAX ? (uint8_t)ADPCM_INDEX_MAX : index;
    s->predictor = predictor;
}

uint8_t adpcm_encode(struct adpcm_state *s, int16_t sample)
{
    const int32_t step = step_table[s->index];
    int32_t diff = (int32_t)sample - s->predictor;
    int32_t delta = step >> 3;
    uint8_t code = 0;

    if (diff < 0) {
        diff = -diff;
        code = 8;
    }
    if (diff >= step) {
        diff -= step;
        delta += step;
        code |= 4;
    }
    if (diff >= (step >> 1)) {
        diff -= step >> 1;
        delta += step >> 1;
        code |= 2;
    }
    if (diff >= (step >> 2)) {
        delta += step >> 2;
        code |= 1;
    }
    s->predictor = saturate16((code & 8) ? s->predictor - delta : s->predictor + delta);
    advance_index(s, code);
    return code;
}

int16_t adpcm_decode(struct adpcm_state *s, uint8_t code)
{
    const int32_t step = step_table[s->index];
    int32_t delta = step >> 3;

    code &= 0x0f;
    if (code & 4) {
        delta += step;
    }
    if (code & 2) {
        delta += step >> 1;
    }
    if (code & 1) {
        delta += step >> 2;
    }
    s->predictor = saturate16((code & 8) ? s->predictor - delta : s->predictor + delta);
    advance_index(s, code);
    return (int16_t)s->predictor;
}

uint16_t adpcm_step(unsigned index)
{
    return index < ADPCM_STEP_COUNT ? step_table[index] : 0;
}

int8_t adpcm_index_adjust(unsigned code)
{
    return code < ADPCM_ADJUST_COUNT ? index_adjust[code] : 0;
}
