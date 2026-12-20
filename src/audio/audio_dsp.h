/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Fixed-point audio DSP of the RRC-1258: silence detector, A-law and linear sample
 * packing, saturating gain.
 *
 * Samples are Q31 words (a 16-bit sample sits in the upper half) unless stated. */
#ifndef RRC_AUDIO_DSP_H
#define RRC_AUDIO_DSP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* (a * b) >> shift, rounded half up, result truncated to 32 bits. This is the
 * only multiply primitive of the audio DSP. Valid for shift 1..32.
 * Inline so that a constant shift (every caller passes 31, several times per sample in the I2S interrupt) compiles to a
 * multiply and a few shifts. Out of line, the variable shift costs two libgcc 64-bit shift calls on ARM7. */
static inline int32_t audio_dsp_mulshift(int32_t a, int32_t b, unsigned shift)
{
    uint64_t product = (uint64_t)((int64_t)a * (int64_t)b);
    uint32_t round_bit = (uint32_t)((product >> (shift - 1)) & 1u);
    return (int32_t)((uint32_t)(product >> shift) + round_bit);
}

/* Gain in -1 dB steps as a Q31 factor: round(2^31 * 10^(-db/20)), saturated at
 * INT32_MAX. The table has 101 entries; larger `db` returns 0. */
enum { AUDIO_DSP_GAIN_DB_MAX = 100 };
int32_t audio_dsp_gain_q31(unsigned db);

/* Multiply a 24-bit sample by (gain_q8 / 256, truncated toward zero) and return
 * it as a Q31 word, saturating at +0x7fffff00 / INT32_MIN. */
int32_t audio_dsp_scale_saturate(int32_t sample24, int32_t gain_q8);

/* ---- silence detector ---- */

enum { AUDIO_SILDET_HYSTERESIS_DB = 12 };

struct audio_sildet {
    bool enabled;
    uint8_t threshold_db;   /* silent when the level falls below gain(threshold_db) */
    bool silent;
    int32_t x_prev;         /* previous input sample */
    int32_t y;              /* high-pass output (saturated), fed back */
    int32_t abs_y;          /* rectified high-pass magnitude (for the level diagnostic) */
    int32_t level;          /* envelope follower, Q31 */
};

/* All state zero, detector off. */
void audio_sildet_init(struct audio_sildet *s);

/* Set the enable flag and the threshold in dB. */
void audio_sildet_set(struct audio_sildet *s, bool enabled, uint8_t threshold_db);

/* Feed one sample (callers only do so while `enabled`). Updates `silent`. */
void audio_sildet_step(struct audio_sildet *s, int32_t sample);

/* ---- sample formats ---- */

enum audio_sample_format {
    AUDIO_FORMAT_ALAW8,    /* one A-law byte per sample */
    AUDIO_FORMAT_L12,      /* two 12-bit samples in 3 bytes */
    AUDIO_FORMAT_L16,      /* 16-bit little-endian */
    AUDIO_FORMAT_ADPCM4,   /* 4-bit IMA ADPCM (src/audio/adpcm.h) */
};

/* Format of a coding number (audio_coding.h numbering, 100 + quality). */
enum audio_sample_format audio_dsp_format(int coding);

/* Frames per RTP packet: packet_ms * rate_khz, capped so the payload stays
 * within 320 bytes (318 for L12). */
unsigned audio_dsp_frames_per_packet(int coding, unsigned packet_ms, unsigned rate_khz, bool stereo);

/* G.711 A-law of the signed top 13 bits of a Q31 sample. */
uint8_t audio_alaw_encode(int32_t sample);
/* G.711 A-law byte to a 16-bit sample. */
int16_t audio_alaw_decode(uint8_t code);

/* Pack/unpack of L12: the pair (a, b) is 3 bytes. */
void audio_l12_pack(uint8_t out[3], int32_t a, int32_t b);
void audio_l12_unpack(const uint8_t in[3], int32_t *a, int32_t *b);

/* L16: a Q31 sample is its upper 16 bits, little-endian. */
void audio_l16_pack(uint8_t out[2], int32_t sample);
int32_t audio_l16_unpack(const uint8_t in[2]);

#endif
