/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../src/audio/audio_dsp.h"
#include "fw_dsp_vectors.h"
#include "test.h"

/* ---- multiply primitive ---- */

static void mulshift_rounds_half_up(void)
{
    CHECK_EQ_INT(0x20000000, audio_dsp_mulshift(0x40000000, 0x40000000, 31));
    CHECK_EQ_INT(1, audio_dsp_mulshift(1, 1, 1));     /* 0.5 -> 1 */
    CHECK_EQ_INT(0, audio_dsp_mulshift(-1, 1, 1));    /* -0.5 -> 0 */
    CHECK_EQ_INT(-1, audio_dsp_mulshift(-3, 1, 1));   /* -1.5 -> -1 */
    CHECK_EQ_INT(0, audio_dsp_mulshift(1, 1, 2));     /* 0.25 */
}

static void mulshift_shift_32_takes_the_high_word(void)
{
    CHECK_EQ_INT(0x3fffffff, audio_dsp_mulshift(INT32_MAX, INT32_MAX, 32));
    CHECK_EQ_INT(1, audio_dsp_mulshift(INT32_MIN, -1, 32));   /* 2^31 / 2^32 = 0.5 -> 1 */
    CHECK_EQ_INT(INT32_MAX, audio_dsp_mulshift(INT32_MAX, 1 << 30, 30));
    /* the result wraps to 32 bits instead of saturating */
    CHECK_EQ_INT(INT32_MIN, audio_dsp_mulshift(INT32_MIN, INT32_MIN, 31));
}

/* ---- gain table ---- */

static void gain_table_matches_reference(void)
{
    for (unsigned db = 0; db < FW_GAIN_COUNT; ++db)
        CHECK_EQ_INT(FW_GAIN_Q31[db], audio_dsp_gain_q31(db));
    CHECK_EQ_INT(0, audio_dsp_gain_q31(AUDIO_DSP_GAIN_DB_MAX + 1));
}

/* ---- saturating scale ---- */

static void scale_saturate_vectors(void)
{
    CHECK_EQ_INT(0x100, audio_dsp_scale_saturate(1, 256));
    CHECK_EQ_INT(0x100, audio_dsp_scale_saturate(1, 511));     /* gain/256 truncates */
    CHECK_EQ_INT(0, audio_dsp_scale_saturate(1, 255));
    CHECK_EQ_INT(-768, audio_dsp_scale_saturate(3, -300));     /* -300/256 = -1 toward zero */
    CHECK_EQ_INT(0x7fffff00, audio_dsp_scale_saturate(0x7fffff, 256));
    CHECK_EQ_INT(0x7fffff00, audio_dsp_scale_saturate(0x400000, 512));   /* 0x800000 overflows */
    CHECK_EQ_INT(INT32_MIN, audio_dsp_scale_saturate(-0x800000, 256));   /* exactly representable */
    CHECK_EQ_INT(INT32_MIN, audio_dsp_scale_saturate(-0x800001, 256));   /* saturated */
    CHECK_EQ_INT((int32_t)0xffffff00, audio_dsp_scale_saturate(-1, 256));
}

/* ---- silence detector ---- */

static struct audio_sildet make(uint8_t db)
{
    struct audio_sildet s;
    audio_sildet_init(&s);
    audio_sildet_set(&s, true, db);
    return s;
}

static void literals_match_reference(void)
{
    CHECK_EQ_INT(FW_SILDET_HIGHPASS, 0x78bb00);
    CHECK_EQ_INT(FW_SILDET_FEEDBACK, 0x717500);
    CHECK_EQ_INT(FW_SILDET_RELEASE_KEEP, 0x7ffdffff);
    CHECK_EQ_INT(FW_FORMAT_MASK_L16, 0x492);
    CHECK_EQ_INT(FW_FORMAT_MASK_L12, 0x249);
}

/* Hand-derived first step from a zero state: y = 0.0037 * x. */
static void first_step_vector(void)
{
    struct audio_sildet s = make(90);
    audio_sildet_step(&s, 0);
    CHECK(s.silent);                 /* level 0 is below gain(90) */
    CHECK_EQ_INT(0, s.level);
    audio_sildet_step(&s, 0x40000000);
    CHECK_EQ_INT(0x3c5d80, s.y);
    CHECK_EQ_INT(0x78bb00, s.level); /* attack: 1/8 of |y| << 4 */
    CHECK(!s.silent);                /* above gain(78) */
}

/* Trace of an independent model of the asm semantics. */
static void trace_vectors(void)
{
    static const struct { int32_t x; int32_t y; int32_t level; } t[] = {
        {0x40000000, 0x3c5d80, 0x78bb00},
        {0x40000000, 0x3582, 0x78b910},
        {0x40000000, 0x2f, 0x78b720},
        {0, (int32_t)0xffc3a280, 0xe25b30},
        {0, (int32_t)0xffffca7e, 0xe257a0},
    };
    struct audio_sildet s = make(90);
    audio_sildet_step(&s, 0);
    for (size_t i = 0; i < sizeof t / sizeof t[0]; ++i) {
        audio_sildet_step(&s, t[i].x);
        CHECK_EQ_INT(t[i].y, s.y);
        CHECK_EQ_INT(t[i].level, s.level);
    }
}

/* A jump from full negative to full positive overflows the high-pass: y
 * saturates to INT32_MAX, and |y| << 4 wraps negative (kept for the same level as v2.95). */
static void high_pass_overflow_quirk(void)
{
    struct audio_sildet s = make(90);
    audio_sildet_step(&s, INT32_MIN);
    CHECK_EQ_INT(-0x78bb00, s.y);
    audio_sildet_step(&s, INT32_MAX);
    CHECK_EQ_INT(INT32_MAX, s.y);
    CHECK_EQ_INT(0xf17230, s.level);   /* release path: 0xfffffff0 is < level */
    audio_sildet_step(&s, INT32_MAX);
    CHECK_EQ_INT(0x717500, s.y);
    CHECK_EQ_INT(0x1b62de0, s.level);
}

/* Silent again only after the level decays below gain(threshold), slowly. */
static void release_is_slow_and_hysteretic(void)
{
    struct audio_sildet s = make(90);
    for (int i = 0; i < 40; ++i)
        audio_sildet_step(&s, i % 2 ? 0x40000000 : -0x40000000);
    CHECK(!s.silent);
    CHECK_EQ_INT(0x77b2570, s.level);
    unsigned steps = 0;
    while (!s.silent && steps < 1000000) {
        audio_sildet_step(&s, 0);
        ++steps;
    }
    CHECK_EQ_INT(106847, steps);
    /* hysteresis: just above gain(90) it stays silent until gain(78) is exceeded */
    s.level = audio_dsp_gain_q31(90) + 1000;
    s.y = 0; s.x_prev = 0;
    audio_sildet_step(&s, 0);
    CHECK(s.silent);
}

/* ---- sample formats ---- */

static void formats_follow_coding_masks(void)
{
    static const enum audio_sample_format want[] = {
        /* 100 */ AUDIO_FORMAT_ALAW8, AUDIO_FORMAT_L12, AUDIO_FORMAT_L16,
        AUDIO_FORMAT_ALAW8, AUDIO_FORMAT_L12, AUDIO_FORMAT_L16,
        AUDIO_FORMAT_ALAW8, AUDIO_FORMAT_L12, AUDIO_FORMAT_L16,
        AUDIO_FORMAT_ALAW8, AUDIO_FORMAT_L12, AUDIO_FORMAT_L16,
        /* 112, 113 */ AUDIO_FORMAT_ADPCM4, AUDIO_FORMAT_ADPCM4,
    };
    for (int c = 100; c <= 113; ++c)
        CHECK_EQ_INT(want[c - 100], audio_dsp_format(c));
    CHECK_EQ_INT(AUDIO_FORMAT_ALAW8, audio_dsp_format(8));
    CHECK_EQ_INT(AUDIO_FORMAT_ALAW8, audio_dsp_format(114));
    CHECK_EQ_INT(AUDIO_FORMAT_ALAW8, audio_dsp_format(-5));
}

static void packet_frames_are_capped(void)
{
    CHECK_EQ_INT(160, audio_dsp_frames_per_packet(100, 20, 8, true));   /* 20 ms * 8 kHz */
    CHECK_EQ_INT(160, audio_dsp_frames_per_packet(100, 40, 8, true));   /* capped */
    CHECK_EQ_INT(320, audio_dsp_frames_per_packet(100, 40, 8, false));
    CHECK_EQ_INT(80, audio_dsp_frames_per_packet(102, 40, 8, true));
    CHECK_EQ_INT(160, audio_dsp_frames_per_packet(102, 40, 8, false));
    CHECK_EQ_INT(106, audio_dsp_frames_per_packet(101, 40, 8, true));
    CHECK_EQ_INT(212, audio_dsp_frames_per_packet(101, 40, 8, false));
    CHECK_EQ_INT(320, audio_dsp_frames_per_packet(112, 40, 16, true));
    CHECK_EQ_INT(640, audio_dsp_frames_per_packet(113, 40, 16, false));
    CHECK_EQ_INT(24, audio_dsp_frames_per_packet(100, 3, 8, true));
}

static void alaw_matches_reference_tables(void)
{
    for (int c = 0; c < 256; ++c)
        CHECK_EQ_INT(FW_ALAW_DECODE[c], audio_alaw_decode((uint8_t)c));
    for (int s = -4096; s < 4096; ++s)
        CHECK_EQ_INT(FW_ALAW_ENCODE[s + 4096], audio_alaw_encode((int32_t)((uint32_t)s << 19)));
    /* low bits below the 13-bit index do not matter */
    CHECK_EQ_INT(FW_ALAW_ENCODE[4096 + 100], audio_alaw_encode((100 << 19) + 0x7ffff));
    CHECK_EQ_INT(FW_ALAW_ENCODE[4096 - 1], audio_alaw_encode(-1));
}

static void l12_pack_roundtrip_keeps_top_12_bits(void)
{
    uint8_t b[3];
    int32_t a, c;
    audio_l12_pack(b, (int32_t)0x12345678, (int32_t)0xabcdef01);
    CHECK_EQ_INT(0x12, b[0]);
    CHECK_EQ_INT(0xab, b[1]);
    CHECK_EQ_INT(0x3c, b[2]);   /* 0x12345678 bits 23..20 = 3, 0xabcdef01 bits 23..20 = c */
    audio_l12_unpack(b, &a, &c);
    CHECK_EQ_INT(0x12300000, a);
    CHECK_EQ_INT((int32_t)0xabc00000, c);
}

static void l16_is_little_endian_upper_half(void)
{
    uint8_t b[2];
    audio_l16_pack(b, (int32_t)0x12345678);
    CHECK_EQ_INT(0x34, b[0]);
    CHECK_EQ_INT(0x12, b[1]);
    CHECK_EQ_INT(0x12340000, audio_l16_unpack(b));
    audio_l16_pack(b, INT32_MIN);
    CHECK_EQ_INT(INT32_MIN, audio_l16_unpack(b));
}

static void sildet_abs_y_tracks_magnitude(void)
{
    struct audio_sildet s;

    audio_sildet_init(&s);
    audio_sildet_set(&s, true, 90);
    audio_sildet_step(&s, 0x10000000);
    CHECK(s.abs_y > 0);
    CHECK_EQ_INT(s.y >= 0 ? s.y : -s.y, s.abs_y);
}

int main(void)
{
    RUN(mulshift_rounds_half_up);
    RUN(mulshift_shift_32_takes_the_high_word);
    RUN(gain_table_matches_reference);
    RUN(scale_saturate_vectors);
    RUN(literals_match_reference);
    RUN(first_step_vector);
    RUN(trace_vectors);
    RUN(high_pass_overflow_quirk);
    RUN(release_is_slow_and_hysteretic);
    RUN(formats_follow_coding_masks);
    RUN(packet_frames_are_capped);
    RUN(alaw_matches_reference_tables);
    RUN(l12_pack_roundtrip_keeps_top_12_bits);
    RUN(l16_is_little_endian_upper_half);
    RUN(sildet_abs_y_tracks_magnitude);
    return test_report("audio_dsp");
}
