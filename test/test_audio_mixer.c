/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../src/audio/audio_mixer.h"
#include "test.h"

#include <stdio.h>
#include <string.h>

/* ---- fixture ---- */

static const uint8_t PEER[4] = {10, 0, 0, 2};

static struct rtp rtp;
static struct rtp_env env;
static struct audio_coding coding;
static struct audio_mixer mx;
static struct audio_tone_mix tones;
static int32_t speech_sample;
static int32_t recorded[8];
static int n_recorded;
static char logs[128];

static bool f_open(void *c, uint16_t port, uint8_t tos) { (void)c; (void)port; (void)tos; return true; }
static void f_close(void *c) { (void)c; }
static void f_send(void *c, const uint8_t ip[4], uint16_t p, const uint8_t *d, size_t n)
{
    (void)c; (void)ip; (void)p; (void)d; (void)n;
}
static void f_ptt(void *c, enum rtp_rx_ptt s) { (void)c; (void)s; }
static void f_clear(void *c) { (void)c; }
static void f_rlog(void *c, uint8_t tag, const char *t) {
    (void)tag; (void)c; (void)t; }

static int32_t h_play(void *c) { (void)c; return speech_sample; }
static void h_record(void *c, int32_t s)
{
    (void)c;
    if (n_recorded < 8)
        recorded[n_recorded++] = s;
}
static void h_tones(void *c, struct audio_tone_mix *out) { (void)c; *out = tones; }
static void h_log(void *c, uint8_t tag, const char *t)
{
    (void)tag;
    (void)c;
    strncat(logs, t, sizeof logs - strlen(logs) - 1);
}

static void setup(int coding_number, unsigned packet_ms, unsigned rate_khz, bool stereo, bool rtp_open)
{
    struct rtp_hal rh = {NULL, f_open, f_close, f_send, f_ptt, f_clear, f_rlog, NULL, NULL, NULL};
    struct audio_mixer_hal mh = {NULL, h_play, h_record, h_tones, h_log};

    memset(&env, 0, sizeof env);
    env.call_active = true;
    env.mode = 2;
    rtp_init(&rtp, &rh, &env);
    if (rtp_open)
        CHECK(rtp_enable(&rtp, PEER, 13001, PEER, 13001));
    rtp_set_jitter_start(&rtp, 1);

    memset(&coding, 0, sizeof coding);
    coding.coding = (int16_t)coding_number;
    coding.packet_ms = (uint8_t)packet_ms;
    coding.rate_khz = (uint8_t)rate_khz;

    memset(&tones, 0, sizeof tones);
    speech_sample = 0;
    n_recorded = 0;
    logs[0] = 0;
    audio_mixer_init(&mx, &mh, &rtp, &coding);
    mx.sw.stereo = stereo;
    mx.sw.tx_enabled = true;
    mx.sw.rx_to_dac = true;
}

/* Deterministic sample generator: spreads over the whole 16-bit range. */
static int32_t sample_at(unsigned n, unsigned salt)
{
    uint32_t v = (n + 1u) * 2654435761u + salt * 40503u;
    return (int32_t)((v >> 8) << 16);
}

static void tick_n(unsigned n, unsigned *counter)
{
    for (unsigned i = 0; i < n; ++i, ++*counter)
        audio_mixer_tick(&mx, sample_at(*counter, 1), sample_at(*counter, 2));
}

/* ---- TX framing ---- */

static void tx_alaw_mono(void)
{
    unsigned n = 0;
    setup(100, 20, 8, false, true);
    tick_n(160, &n);
    const uint8_t *p = rtp.tx_buf[0];
    CHECK_EQ_INT(100, p[1]);
    CHECK_EQ_INT(0, p[2]);
    CHECK_EQ_INT(1, p[3]);
    CHECK_EQ_INT(0, p[12]);
    CHECK_EQ_INT(0, p[13]);
    CHECK_EQ_INT(160, p[14] | (p[15] << 8));
    for (unsigned i = 0; i < 160; ++i)
        CHECK_EQ_INT(audio_alaw_encode(sample_at(i, 1)), p[16 + i]);
    CHECK_EQ_INT(160, mx.tx.pos);

    tick_n(1, &n);   /* the next tick opens the next packet in the other buffer */
    CHECK_EQ_INT(2, rtp.tx_buf[1][3]);
    CHECK_EQ_INT(audio_alaw_encode(sample_at(160, 1)), rtp.tx_buf[1][16]);
}

static void tx_alaw_stereo_and_limits(void)
{
    unsigned n = 0;
    setup(100, 40, 24, true, true);   /* wants 960, A-law stereo limit is 160 */
    tick_n(160, &n);
    const uint8_t *p = rtp.tx_buf[0];
    CHECK_EQ_INT(1, p[13]);
    CHECK_EQ_INT(160, p[14] | (p[15] << 8));
    for (unsigned i = 0; i < 160; ++i) {
        CHECK_EQ_INT(audio_alaw_encode(sample_at(i, 1)), p[16 + 2 * i]);
        CHECK_EQ_INT(audio_alaw_encode(sample_at(i, 2)), p[17 + 2 * i]);
    }
    setup(100, 40, 24, false, true);
    tick_n(1, &n);
    CHECK_EQ_INT(320, rtp.tx_buf[0][14] | (rtp.tx_buf[0][15] << 8));   /* mono doubles the limit */
}

static void tx_l16_stereo(void)
{
    unsigned n = 0;
    setup(102, 20, 8, true, true);
    tick_n(80, &n);
    const uint8_t *p = rtp.tx_buf[0];
    CHECK_EQ_INT(80, p[14] | (p[15] << 8));
    for (unsigned i = 0; i < 80; ++i) {
        uint8_t ref[4];
        audio_l16_pack(ref, sample_at(i, 1));
        audio_l16_pack(ref + 2, sample_at(i, 2));
        CHECK(memcmp(ref, &p[16 + 4 * i], 4) == 0);
    }
}

static void tx_l12_mono_carries_odd_sample(void)
{
    unsigned n = 0;
    setup(101, 5, 1, false, true);   /* 5 frames per packet: odd */
    tick_n(6, &n);
    const uint8_t *p0 = rtp.tx_buf[0];
    CHECK_EQ_INT(5, p0[14]);
    uint8_t ref[3];
    audio_l12_pack(ref, sample_at(0, 1), sample_at(1, 1));
    CHECK(memcmp(ref, &p0[16], 3) == 0);
    audio_l12_pack(ref, sample_at(2, 1), sample_at(3, 1));
    CHECK(memcmp(ref, &p0[19], 3) == 0);
    /* sample 4 stayed held; packet 2 starts with the pair (4, 5) */
    audio_l12_pack(ref, sample_at(4, 1), sample_at(5, 1));
    CHECK(memcmp(ref, &rtp.tx_buf[1][16], 3) == 0);
}

static void tx_l12_stereo(void)
{
    unsigned n = 0;
    setup(104, 20, 12, true, true);
    tick_n(106, &n);
    CHECK_EQ_INT(106, rtp.tx_buf[0][14]);
    for (unsigned i = 0; i < 106; ++i) {
        uint8_t ref[3];
        audio_l12_pack(ref, sample_at(i, 1), sample_at(i, 2));
        CHECK(memcmp(ref, &rtp.tx_buf[0][16 + 3 * i], 3) == 0);
    }
}

static void tx_adpcm(void)
{
    unsigned n = 0;
    struct adpcm_state ref[2];
    adpcm_init(&ref[0]);
    adpcm_init(&ref[1]);

    setup(113, 10, 16, true, true);   /* stereo ADPCM: 160 frames, 16 kHz */
    tick_n(160, &n);
    const uint8_t *p = rtp.tx_buf[0];
    CHECK_EQ_INT(160, p[14] | (p[15] << 8));
    CHECK_EQ_INT(0, p[16] | p[17] | p[18] | p[19] | p[20] | p[21]);   /* initial headers */
    for (unsigned i = 0; i < 160; ++i) {
        uint8_t lo = adpcm_encode(&ref[0], (int16_t)(sample_at(i, 1) >> 16));
        uint8_t hi = adpcm_encode(&ref[1], (int16_t)(sample_at(i, 2) >> 16));
        CHECK_EQ_INT(lo | (hi << 4), p[22 + i]);
    }
    tick_n(1, &n);   /* second packet: header = state after the first */
    const uint8_t *q = rtp.tx_buf[1];
    CHECK_EQ_INT(ref[0].index, q[16]);
    CHECK_EQ_INT((ref[0].predictor >> 8) & 0xff, q[17]);
    CHECK_EQ_INT(ref[0].predictor & 0xff, q[18]);
    CHECK_EQ_INT(ref[1].index, q[19]);
    CHECK_EQ_INT((ref[1].predictor >> 8) & 0xff, q[20]);
    CHECK_EQ_INT(ref[1].predictor & 0xff, q[21]);
}

/* 40 ms of stereo ADPCM needs 342 bytes, more than the packet holds: writing stops at the end. */
static void tx_adpcm_overlong_packet_is_cut(void)
{
    unsigned n = 0;
    setup(113, 40, 16, true, true);
    tick_n(320, &n);
    CHECK_EQ_INT(320, rtp.tx_buf[0][14] | (rtp.tx_buf[0][15] << 8));
    CHECK_EQ_INT(RTP_PKT_MAX - RTP_DATA_OFFSET, mx.tx.pos);
}

static void tx_adpcm_mono_pairs(void)
{
    unsigned n = 0;
    struct adpcm_state ref;
    adpcm_init(&ref);
    setup(112, 20, 8, false, true);
    tick_n(160, &n);
    const uint8_t *p = rtp.tx_buf[0];
    CHECK_EQ_INT(160, p[14] | (p[15] << 8));
    for (unsigned i = 0; i < 80; ++i) {
        uint8_t a = adpcm_encode(&ref, (int16_t)(sample_at(2 * i, 1) >> 16));
        uint8_t b = adpcm_encode(&ref, (int16_t)(sample_at(2 * i + 1, 1) >> 16));
        CHECK_EQ_INT(a | (b << 4), p[19 + i]);
    }
}

static void tx_without_buffer(void)
{
    unsigned n = 0;
    setup(100, 20, 8, false, false);   /* RTP not enabled: no buffer */
    tick_n(1, &n);
    CHECK(mx.tx.buf == NULL);
    CHECK_EQ_INT(1, mx.tx.seq);
    CHECK_EQ_INT(160, mx.tx.frames);   /* unchanged: set only when a buffer exists */
    tick_n(159, &n);
    CHECK_EQ_INT(1, mx.tx.seq);
    tick_n(1, &n);
    CHECK_EQ_INT(2, mx.tx.seq);        /* retry after a full period; the sequence advanced anyway */
}

static void tx_coding_zero_is_g711_and_latched(void)
{
    unsigned n = 0;
    setup(0, 20, 8, false, true);
    tick_n(1, &n);
    CHECK_EQ_INT(8, rtp.tx_buf[0][1]);
    coding.coding = 102;               /* a change applies from the next packet */
    tick_n(159, &n);
    CHECK_EQ_INT(160, mx.tx.pos);
    tick_n(1, &n);
    CHECK_EQ_INT(102, rtp.tx_buf[1][1]);
}

/* ---- RX decode ---- */

/* The main loop calls rtp_send() on every pass, which pops the delivered frame. */
static void rx_tick(struct audio_mixer *m)
{
    audio_mixer_tick(m, 0, 0);
    rtp_send(&rtp);
}

static void put_frame(uint8_t pt, bool stereo, unsigned frames, const uint8_t *payload, size_t payload_len,
                      uint16_t seq)
{
    uint8_t b[RTP_PKT_MAX];
    memset(b, 0, sizeof b);
    b[0] = 0x80;
    b[1] = pt;
    b[2] = (uint8_t)(seq >> 8);
    b[3] = (uint8_t)seq;
    const uint32_t ts = (uint32_t)seq * frames;
    b[4] = (uint8_t)(ts >> 24);
    b[5] = (uint8_t)(ts >> 16);
    b[6] = (uint8_t)(ts >> 8);
    b[7] = (uint8_t)ts;
    b[11] = 1;
    b[13] = stereo ? 1 : 0;
    b[14] = (uint8_t)frames;
    b[15] = (uint8_t)(frames >> 8);
    memcpy(&b[16], payload, payload_len);
    CHECK(rtp_receive(&rtp, PEER, 13001, b, 16 + payload_len));
}

static void rx_alaw_mono(void)
{
    uint8_t pay[160];
    for (unsigned i = 0; i < 160; ++i)
        pay[i] = (uint8_t)(i * 7 + 3);
    setup(100, 20, 8, false, true);
    put_frame(100, false, 160, pay, sizeof pay, 5);

    rx_tick(&mx);    /* nothing yet; the packet is taken after this tick */
    CHECK_EQ_INT(0, mx.out_l);
    CHECK_EQ_INT(0, strcmp("\naudio: rx coding 100\n", logs));
    for (unsigned i = 0; i < 160; ++i) {
        rx_tick(&mx);
        CHECK_EQ_INT((int32_t)((uint32_t)(uint16_t)audio_alaw_decode(pay[i]) << 16), mx.out_l);
        CHECK_EQ_INT(mx.out_l, mx.out_r);   /* mono is copied to both channels */
    }
    rx_tick(&mx);    /* packet used up; no further one: silence */
    CHECK_EQ_INT(0, mx.out_l);
    CHECK_EQ_INT(0, strcmp("\naudio: rx coding 100\n", logs));   /* logged once */
}

/* An underrun can end before its fade reaches zero. Resume from the current output, not from the new packet's level. */
static void smooth_short_underrun_reverses_fade(void)
{
    uint8_t loud[160], quiet[160];
    memset(loud, 0xaa, sizeof loud);
    memset(quiet, 0xd5, sizeof quiet);
    const int32_t level = (int32_t)audio_alaw_decode(loud[0]) * 65536;
    const int32_t quiet_level = (int32_t)audio_alaw_decode(quiet[0]) * 65536;
    const unsigned ramp = 1u << AUDIO_MIXER_RAMP_SHIFT_LOW;

    setup(100, 20, 8, false, true);
    rtp_set_smooth_playout(&rtp, true);
    CHECK(!rtp_smooth_playout(&rtp));
    CHECK(rtp_enable(&rtp, PEER, 13001, PEER, 13001));
    put_frame(100, false, 160, loud, sizeof loud, 5);
    rx_tick(&mx);
    rx_tick(&mx);
    CHECK_EQ_INT(level / (int32_t)ramp, mx.out_l);
    for (unsigned i = 1; i < 160; ++i)
        rx_tick(&mx);
    CHECK_EQ_INT(level, mx.out_l);
    put_frame(100, false, 160, quiet, sizeof quiet, 6);
    for (unsigned i = 1; i <= 8; ++i) {
        rx_tick(&mx);
        CHECK_EQ_INT((level / (int32_t)ramp) * (int32_t)(ramp - i), mx.out_l);
    }
    int32_t end = mx.out_l;
    rx_tick(&mx);
    CHECK_EQ_INT((end >> AUDIO_MIXER_RAMP_SHIFT_LOW) * (int32_t)(ramp - 1) + quiet_level / (int32_t)ramp, mx.out_l);
    for (unsigned i = 1; i < ramp; ++i)
        rx_tick(&mx);
    CHECK_EQ_INT(quiet_level, mx.out_l);
}

static void smooth_missing_packet_preserves_audio_timing(void)
{
    uint8_t pay[160];
    memset(pay, 0xaa, sizeof pay);
    const int32_t level = (int32_t)audio_alaw_decode(pay[0]) * 65536;
    const unsigned ramp = 1u << AUDIO_MIXER_RAMP_SHIFT_LOW;

    setup(100, 20, 8, false, false);
    rtp_set_smooth_playout(&rtp, true);
    CHECK(rtp_enable(&rtp, PEER, 13001, PEER, 13001));
    put_frame(100, false, 160, pay, sizeof pay, 5);
    put_frame(100, false, 160, pay, sizeof pay, 7);
    rx_tick(&mx);
    for (unsigned i = 0; i < 160; ++i)
        rx_tick(&mx);
    CHECK_EQ_INT(level, mx.out_l);
    CHECK_EQ_INT(1, rtp.queue_len);
    for (unsigned i = 1; i <= 160; ++i) {
        rx_tick(&mx);
        CHECK_EQ_INT(i < ramp ? (level / (int32_t)ramp) * (int32_t)(ramp - i) : 0, mx.out_l);
    }
    rx_tick(&mx);
    CHECK_EQ_INT(level / (int32_t)ramp, mx.out_l);
    CHECK_EQ_INT(1, rtp.stats.rx_gap_filled);
    CHECK_EQ_INT(1, rtp.queue_len);   /* packet 7 plays; the interrupt frees it when it asks for the next one */
}

static void noise_fill_decays_and_recovers(void)
{
    uint8_t pay[160];
    memset(pay, 0xaa, sizeof pay);
    const int32_t level = (int32_t)audio_alaw_decode(pay[0]) * 65536;

    setup(100, 20, 8, false, false);
    rtp_set_concealment(&rtp, true);
    CHECK(rtp_enable(&rtp, PEER, 13001, PEER, 13001));
    CHECK(rtp_smooth_playout(&rtp));
    put_frame(100, false, 160, pay, sizeof pay, 5);
    put_frame(100, false, 160, pay, sizeof pay, 9);
    rx_tick(&mx);
    for (unsigned i = 0; i < 160; ++i)
        rx_tick(&mx);
    CHECK_EQ_INT(level, mx.out_l);
    const int32_t tracked = mx.rx.noise_level[0];
    CHECK(tracked > 0);
    bool nonzero = false;
    for (unsigned gap = 0; gap < 3; ++gap) {
        CHECK_EQ_INT(tracked >> gap, mx.rx.noise_level[0]);
        for (unsigned i = 0; i < 160; ++i) {
            rx_tick(&mx);
            if (i >= 32 && mx.out_l != 0)
                nonzero = true;
            CHECK_EQ_INT(mx.out_l, mx.out_r);
        }
    }
    CHECK(nonzero);
    CHECK_EQ_INT(3, rtp.stats.rx_concealed);
    for (unsigned i = 0; i < 32; ++i)
        rx_tick(&mx);
    CHECK_EQ_INT(level, mx.out_l);
}

/* Adaptive delay: a repeated packet starts with a crossfade from the last output; the packet after it continues as is. */
static void adapt_repeat_crossfades(void)
{
    uint8_t a[160], b[160];
    memset(a, 0xaa, 80);
    memset(a + 80, 0xd5, 80);
    memset(b, 0xaa, sizeof b);
    const int32_t loud = (int32_t)audio_alaw_decode(0xaa) * 65536;
    const int32_t quiet = (int32_t)audio_alaw_decode(0xd5) * 65536;
    const unsigned shift = AUDIO_MIXER_RAMP_SHIFT_LOW, ramp = 1u << shift;

    setup(100, 20, 8, false, false);
    rtp_set_adaptive_delay(&rtp, true);
    CHECK(rtp_enable(&rtp, PEER, 13001, PEER, 13001));
    CHECK(rtp_smooth_playout(&rtp));
    put_frame(100, false, 160, a, sizeof a, 5);
    put_frame(100, false, 160, b, sizeof b, 6);
    rx_tick(&mx);
    for (unsigned i = 0; i < 159; ++i)
        rx_tick(&mx);
    rtp.adjust = 1;                 /* what the main loop asks for when the level stays low */
    rx_tick(&mx);
    CHECK_EQ_INT(quiet, mx.out_l);  /* end of packet 5 */
    rx_tick(&mx);                   /* packet 5 again, faded in from where it ended */
    CHECK_EQ_INT((quiet >> shift) * (int32_t)(ramp - 1) + (loud >> shift), mx.out_l);
    for (unsigned i = 1; i < 160; ++i)
        rx_tick(&mx);
    CHECK_EQ_INT(quiet, mx.out_l);
    rx_tick(&mx);                   /* packet 6 follows packet 5 as sent: no fade */
    CHECK_EQ_INT(loud, mx.out_l);
    CHECK_EQ_INT(1, rtp.stats.rx_adapt_repeat);
    CHECK_EQ_INT(0, rtp.adjust);
}

/* A fade to silence that finished at 8 kHz (32 steps) stays finished when the coding changes to 16 kHz (64 steps) while the
 * source is still silence, as between two calls: it must not run again from the sample it started at. */
static void smooth_finished_fade_survives_rate_change(void)
{
    uint8_t pay[160];
    memset(pay, 0xaa, sizeof pay);
    const int32_t level = (int32_t)audio_alaw_decode(pay[0]) * 65536;
    unsigned heard = 0;

    setup(100, 20, 8, false, false);
    rtp_set_smooth_playout(&rtp, true);
    CHECK(rtp_enable(&rtp, PEER, 13001, PEER, 13001));
    put_frame(100, false, 160, pay, sizeof pay, 5);
    for (unsigned i = 0; i <= 160; ++i)
        rx_tick(&mx);
    CHECK_EQ_INT(level, mx.out_l);
    for (unsigned i = 0; i < 2u << AUDIO_MIXER_RAMP_SHIFT_LOW; ++i)   /* the stream has ended: the fade, then silence */
        rx_tick(&mx);
    CHECK_EQ_INT(0, mx.out_l);
    coding.rate_khz = 16;
    for (unsigned i = 0; i < 2u << AUDIO_MIXER_RAMP_SHIFT_HIGH; ++i) {
        rx_tick(&mx);
        if (mx.out_l != 0)
            ++heard;
    }
    CHECK_EQ_INT(0, heard);
}

static bool between_silence_and(int32_t level, int32_t v)
{
    return level >= 0 ? v >= 0 && v <= level : v <= 0 && v >= level;
}

/* One loud packet faded in, then the fade to silence after it; each fade starts at the rate `from` and goes on at `to` from
 * step at + 1. Every output must lie between silence and the packet level (no gain above full scale, no negative tail), and
 * each fade must be over within the longest ramp. */
static void ramp_rate_change(uint8_t from, uint8_t to, unsigned at)
{
    uint8_t pay[160];
    memset(pay, 0xaa, sizeof pay);
    const int32_t level = (int32_t)audio_alaw_decode(pay[0]) * 65536;
    const unsigned longest = 1u << AUDIO_MIXER_RAMP_SHIFT_HIGH;
    unsigned outside = 0;

    setup(100, 20, from, false, false);
    rtp_set_smooth_playout(&rtp, true);
    CHECK(rtp_enable(&rtp, PEER, 13001, PEER, 13001));
    put_frame(100, false, 160, pay, sizeof pay, 5);
    rx_tick(&mx);
    for (unsigned i = 1; i <= 160; ++i) {
        if (i == at + 1)
            coding.rate_khz = to;
        rx_tick(&mx);
        if (!between_silence_and(level, mx.out_l))
            ++outside;
        if (i == longest)
            CHECK_EQ_INT(level, mx.out_l);
    }
    coding.rate_khz = from;
    for (unsigned i = 1; i <= longest; ++i) {
        if (i == at + 1)
            coding.rate_khz = to;
        rx_tick(&mx);
        if (!between_silence_and(level, mx.out_l))
            ++outside;
    }
    CHECK_EQ_INT(0, mx.out_l);
    CHECK_EQ_INT(0, outside);
}

static void smooth_rate_change_mid_ramp_stays_in_range(void)
{
    ramp_rate_change(16, 8, 40);   /* already past the new, shorter length: the fade ends at once */
    ramp_rate_change(8, 16, 20);   /* the fade goes on to the new, longer length */
}

/* A call without smooth playout abandons a fade that was still running; the next call with smooth playout must not take it
 * up again from the sample it started at. */
static void smooth_ramp_abandoned_by_plain_call(void)
{
    uint8_t pay[160];
    memset(pay, 0xaa, sizeof pay);
    unsigned heard = 0;

    setup(100, 20, 8, false, false);
    rtp_set_smooth_playout(&rtp, true);
    CHECK(rtp_enable(&rtp, PEER, 13001, PEER, 13001));
    put_frame(100, false, 160, pay, sizeof pay, 5);
    for (unsigned i = 0; i <= 160 + 8; ++i)   /* the packet, then 8 steps of the fade to silence */
        rx_tick(&mx);
    CHECK(mx.out_l != 0);
    rtp_set_smooth_playout(&rtp, false);
    CHECK(rtp_enable(&rtp, PEER, 13001, PEER, 13001));
    CHECK(!rtp_smooth_playout(&rtp));
    rx_tick(&mx);
    CHECK_EQ_INT(0, mx.out_l);
    rtp_set_smooth_playout(&rtp, true);
    CHECK(rtp_enable(&rtp, PEER, 13001, PEER, 13001));
    for (unsigned i = 0; i < 1u << AUDIO_MIXER_RAMP_SHIFT_HIGH; ++i) {
        rx_tick(&mx);
        if (mx.out_l != 0)
            ++heard;
    }
    CHECK_EQ_INT(0, heard);
}

/* rtp_enable releases every queue buffer, also the one the mixer is reading, and the next packet is copied into it. With
 * smooth playout the old packet fades out from its last sample over the rest of its period; none of the new packet's
 * samples play until its own turn, when it fades in. */
static void smooth_queue_release_mid_packet_fades_out(void)
{
    uint8_t a[160], b[160];
    memset(a, 0xaa, sizeof a);
    memset(b, 0x2a, sizeof b);
    const int32_t level_a = (int32_t)audio_alaw_decode(0xaa) * 65536;
    const int32_t level_b = (int32_t)audio_alaw_decode(0x2a) * 65536;
    const unsigned shift = AUDIO_MIXER_RAMP_SHIFT_LOW, ramp = 1u << shift;

    setup(100, 20, 8, false, false);
    rtp_set_smooth_playout(&rtp, true);
    CHECK(rtp_enable(&rtp, PEER, 13001, PEER, 13001));
    put_frame(100, false, 160, a, sizeof a, 5);
    for (unsigned i = 0; i <= 80; ++i)
        rx_tick(&mx);
    CHECK_EQ_INT(level_a, mx.out_l);
    CHECK(rtp_enable(&rtp, PEER, 13001, PEER, 13001));   /* a new call while packet 5 is half played */
    put_frame(100, false, 160, b, sizeof b, 1);
    CHECK(mx.rx.data == rtp.slot[1]->data);              /* the new packet is in the buffer being read */
    for (unsigned i = 1; i <= 80; ++i) {
        rx_tick(&mx);
        CHECK_EQ_INT(i < ramp ? (level_a >> shift) * (int32_t)(ramp - i) : 0, mx.out_l);
    }
    rx_tick(&mx);
    CHECK_EQ_INT(level_b >> shift, mx.out_l);
}

/* The same without smooth playout, on mono L12 stopped after an odd sample, with the second sample of a group held: the
 * rest of the period is silence, without the new packet's samples or the held one, and the new packet then plays from its
 * first sample. */
static void rx_queue_release_mid_packet_stops_reading(void)
{
    enum { FRAMES = 160, PLAYED = 41 };
    uint8_t a[FRAMES / 2 * 3], b[FRAMES / 2 * 3];
    int32_t want[FRAMES];
    unsigned heard = 0, bad = 0;

    for (unsigned i = 0; i < FRAMES; i += 2) {
        audio_l12_pack(&a[i / 2 * 3], sample_at(i, 3), sample_at(i + 1, 3));
        want[i] = sample_at(i, 4) & (int32_t)0xfff00000;
        want[i + 1] = sample_at(i + 1, 4) & (int32_t)0xfff00000;
        audio_l12_pack(&b[i / 2 * 3], want[i], want[i + 1]);
    }
    setup(101, 20, 8, false, true);
    put_frame(101, false, FRAMES, a, sizeof a, 5);
    for (unsigned i = 0; i <= PLAYED; ++i)
        rx_tick(&mx);
    CHECK(mx.rx.l12_held);
    rtp_disable(&rtp);
    CHECK(rtp_enable(&rtp, PEER, 13001, PEER, 13001));
    put_frame(101, false, FRAMES, b, sizeof b, 1);
    CHECK(mx.rx.data == rtp.slot[1]->data);
    for (unsigned i = PLAYED; i < FRAMES; ++i) {
        rx_tick(&mx);
        if (mx.out_l != 0)
            ++heard;
    }
    CHECK_EQ_INT(0, heard);
    for (unsigned i = 0; i < FRAMES; ++i) {
        rx_tick(&mx);
        if (i == 0)
            CHECK_EQ_INT(want[0], mx.out_l);
        if (mx.out_l != want[i])
            ++bad;
    }
    CHECK_EQ_INT(0, bad);
}

static void rx_frame_count_is_capped(void)
{
    uint8_t pay[320];
    memset(pay, 0xd5, sizeof pay);   /* A-law "zero" */
    setup(100, 20, 8, false, true);
    put_frame(100, false, 400, pay, sizeof pay, 1);   /* claims 400, A-law mono limit is 320 */
    rx_tick(&mx);
    CHECK_EQ_INT(320, mx.rx.frames);
}

static void rx_stereo_swap(void)
{
    uint8_t pay[320];
    for (unsigned i = 0; i < 320; ++i)
        pay[i] = (uint8_t)(i * 5 + 1);
    setup(100, 20, 8, true, true);
    put_frame(100, true, 160, pay, sizeof pay, 1);
    rx_tick(&mx);
    rx_tick(&mx);
    int32_t l = (int32_t)((uint32_t)(uint16_t)audio_alaw_decode(pay[0]) << 16);
    int32_t r = (int32_t)((uint32_t)(uint16_t)audio_alaw_decode(pay[1]) << 16);
    CHECK_EQ_INT(l, mx.out_l);
    CHECK_EQ_INT(r, mx.out_r);

    mx.sw.channel_swap = true;         /* only with "Control panel" */
    rx_tick(&mx);
    CHECK_EQ_INT((int32_t)((uint32_t)(uint16_t)audio_alaw_decode(pay[2]) << 16), mx.out_l);
    mx.sw.control_panel = true;
    rx_tick(&mx);
    CHECK_EQ_INT((int32_t)((uint32_t)(uint16_t)audio_alaw_decode(pay[5]) << 16), mx.out_l);
    CHECK_EQ_INT((int32_t)((uint32_t)(uint16_t)audio_alaw_decode(pay[4]) << 16), mx.out_r);
}

static void rx_l16_and_l12_mono(void)
{
    uint8_t pay[320];
    int32_t s[8] = {0x12340000, (int32_t)0xedcb0000, 0x00010000, 0x7fff0000,
                    (int32_t)0x80000000, 0x00a50000, (int32_t)0xff5b0000, 0x01230000};

    setup(102, 5, 1, false, true);
    for (unsigned i = 0; i < 4; ++i)
        audio_l16_pack(&pay[2 * i], s[i]);
    put_frame(102, false, 4, pay, 8, 1);
    rx_tick(&mx);
    for (unsigned i = 0; i < 4; ++i) {
        rx_tick(&mx);
        CHECK_EQ_INT(s[i], mx.out_l);
    }

    setup(101, 5, 1, false, true);
    int32_t t[4] = {0x12300000, (int32_t)0xedc00000, 0x00010000 & (int32_t)0xfff00000, 0x7ff00000};
    audio_l12_pack(&pay[0], t[0], t[1]);
    audio_l12_pack(&pay[3], t[2], t[3]);
    put_frame(101, false, 4, pay, 6, 1);
    rx_tick(&mx);
    for (unsigned i = 0; i < 4; ++i) {
        rx_tick(&mx);
        CHECK_EQ_INT(t[i], mx.out_l);
    }
}

static void rx_adpcm_headers_and_nibbles(void)
{
    uint8_t pay[8];
    struct adpcm_state dec;

    setup(112, 20, 8, false, true);
    /* header: index 20, predictor 0x1234; then 4 bytes = 8 nibbles */
    pay[0] = 20;
    pay[1] = 0x12;
    pay[2] = 0x34;
    for (unsigned i = 0; i < 4; ++i)
        pay[3 + i] = (uint8_t)(0x21 + 0x44 * i);
    put_frame(112, false, 8, pay, 7, 1);
    adpcm_set_state(&dec, 20, 0x1234);
    rx_tick(&mx);
    for (unsigned i = 0; i < 8; ++i) {
        uint8_t code = (i & 1) ? (uint8_t)(pay[3 + i / 2] >> 4) : (uint8_t)(pay[3 + i / 2] & 0xf);
        int32_t want = (int32_t)((uint32_t)(uint16_t)adpcm_decode(&dec, code) << 16);
        rx_tick(&mx);
        CHECK_EQ_INT(want, mx.out_l);
    }
}

/* Every coding survives TX -> RTP -> RX with the loss its format implies. */
static void loopback_all_codings(void)
{
    static const int codings[] = {100, 101, 102, 103, 104, 105, 106, 107, 108, 109, 110, 111, 112, 113};

    for (size_t k = 0; k < sizeof codings / sizeof codings[0]; ++k) {
        for (int stereo = 0; stereo < 2; ++stereo) {
            int c = codings[k];
            unsigned rate = audio_coding_rate(c) / 1000u;
            unsigned n = 0;
            setup(c, 10, rate, stereo != 0, true);
            unsigned frames = audio_dsp_frames_per_packet(c, 10, rate, stereo != 0);
            tick_n(frames, &n);

            uint8_t pkt[RTP_PKT_MAX];
            uint8_t used = rtp.tx_cur;
            size_t bytes = RTP_PKT_MAX;
            memcpy(pkt, rtp.tx_buf[used], bytes);
            CHECK_EQ_INT(c, pkt[1]);
            pkt[0] = 0x80;
            pkt[11] = 1;

            struct rtp_hal rh = {NULL, f_open, f_close, f_send, f_ptt, f_clear, f_rlog, NULL, NULL, NULL};
            struct audio_mixer_hal mh = {NULL, NULL, NULL, NULL, NULL};
            struct audio_mixer rxm;
            memset(&env, 0, sizeof env);
            env.call_active = true;
            rtp_init(&rtp, &rh, &env);
            CHECK(rtp_enable(&rtp, PEER, 13001, PEER, 13001));
            rtp_set_jitter_start(&rtp, 1);
            CHECK(rtp_receive(&rtp, PEER, 13001, pkt, bytes));
            audio_mixer_init(&rxm, &mh, &rtp, &coding);
            rxm.sw.rx_to_dac = true;
            rx_tick(&rxm);

            struct adpcm_state e[2], d[2];
            adpcm_init(&e[0]); adpcm_init(&e[1]);
            adpcm_init(&d[0]); adpcm_init(&d[1]);
            unsigned bad = 0;
            for (unsigned i = 0; i < frames; ++i) {
                int32_t in[2] = {sample_at(i, 1), sample_at(i, 2)};
                int32_t want[2];
                for (int ch = 0; ch < 2; ++ch) {
                    switch (audio_dsp_format(c)) {
                    case AUDIO_FORMAT_L16: want[ch] = in[ch] & (int32_t)0xffff0000; break;
                    case AUDIO_FORMAT_L12: want[ch] = in[ch] & (int32_t)0xfff00000; break;
                    case AUDIO_FORMAT_ADPCM4:
                        want[ch] = (int32_t)((uint32_t)(uint16_t)adpcm_decode(
                                                 &d[ch], adpcm_encode(&e[ch], (int16_t)(in[ch] >> 16)))
                                             << 16);
                        break;
                    default:
                        want[ch] = (int32_t)((uint32_t)(uint16_t)audio_alaw_decode(audio_alaw_encode(in[ch])) << 16);
                        break;
                    }
                }
                rx_tick(&rxm);
                if (!stereo)
                    want[1] = want[0];
                if (rxm.out_l != want[0] || rxm.out_r != want[1])
                    ++bad;
            }
            if (bad != 0)
                fprintf(stderr, "loopback coding %d stereo %d: %u mismatches\n", c, stereo, bad);
            CHECK_EQ_INT(0, bad);
        }
    }
}

/* ---- source selection ---- */

static void idle_pattern_when_tx_disabled(void)
{
    setup(100, 20, 8, true, true);
    mx.sw.tx_enabled = false;
    audio_mixer_tick(&mx, 0x11110000, 0x22220000);
    CHECK_EQ_INT(AUDIO_MIXER_IDLE_TX_LEFT, mx.tx_l);
    CHECK_EQ_INT(AUDIO_MIXER_IDLE_TX_RIGHT, mx.tx_r);
}

static void tone_and_speech_priorities(void)
{
    setup(100, 20, 8, true, true);
    audio_mixer_tick(&mx, 0x11110000, 0x22220000);
    CHECK_EQ_INT(0x11110000, mx.tx_l);
    CHECK_EQ_INT(0x22220000, mx.tx_r);

    tones.remote_active = true;
    tones.remote = 0x3333000;
    audio_mixer_tick(&mx, 0x11110000, 0x22220000);
    CHECK_EQ_INT(0x3333000, mx.tx_l);
    CHECK_EQ_INT(0x3333000, mx.tx_r);

    tones.local_active = true;
    tones.local = 0x4444000;
    mx.out_r = 77;
    audio_mixer_tick(&mx, 0, 0);
    CHECK_EQ_INT(0x4444000, mx.out_l);
    CHECK_EQ_INT(0x4444000, mx.out_r);

    /* a speech playback on the way out: speaker gets it, right channel keeps its value */
    memset(&tones, 0, sizeof tones);
    mx.sw.play_to_dac = true;
    speech_sample = 0x5555000;
    audio_mixer_tick(&mx, 0, 0);
    CHECK_EQ_INT(0x5555000, mx.out_l);
    CHECK_EQ_INT(0x4444000, mx.out_r);
    CHECK_EQ_INT(0, mx.tx_l);                /* the microphone, not the speech, goes to the network */

    mx.sw.play_to_dac = false;
    mx.sw.play_to_tx = true;
    audio_mixer_tick(&mx, 0x111000, 0x222000);
    CHECK_EQ_INT(0x5555000, mx.tx_l);
    CHECK_EQ_INT(0, mx.tx_r);                 /* tx_r is not refreshed while the speech feeds tx */
    CHECK_EQ_INT(0, mx.out_l);                /* the speaker still gets the received audio (silence here) */
}

static void recorders(void)
{
    setup(100, 20, 8, false, true);
    mx.sw.record_mic = true;
    mx.sw.record_dac = true;
    tones.local_active = true;
    tones.local = 0x1000000;
    audio_mixer_tick(&mx, 0x7000000, 0);
    CHECK_EQ_INT(2, n_recorded);
    CHECK_EQ_INT(0x7000000, recorded[0]);
    CHECK_EQ_INT(0x1000000, recorded[1]);
}

static void mute_and_tail(void)
{
    uint8_t pay[160];
    memset(pay, 0x2a, sizeof pay);
    setup(100, 20, 8, false, true);
    put_frame(100, false, 160, pay, sizeof pay, 1);
    audio_mixer_tick(&mx, 0, 0);
    audio_mixer_tick(&mx, 0, 0);
    CHECK(mx.out_l != 0);

    audio_mixer_ptt_mute(&mx, true, false, 5);
    audio_mixer_tick(&mx, 0, 0);
    CHECK_EQ_INT(0, mx.out_l);
    audio_mixer_ptt_mute(&mx, false, false, 1);   /* tail of 8 ticks */
    CHECK_EQ_INT(8, mx.mute_hold);
    for (int i = 0; i < 7; ++i) {
        audio_mixer_tick(&mx, 0, 0);
        CHECK_EQ_INT(0, mx.out_l);
    }
    audio_mixer_tick(&mx, 0, 0);       /* the tick that reaches zero is still muted */
    CHECK_EQ_INT(0, mx.out_l);
    CHECK(!mx.mute);
    audio_mixer_tick(&mx, 0, 0);
    CHECK(mx.out_l != 0);

    audio_mixer_ptt_mute(&mx, true, false, 0);
    CHECK(mx.mute);
    audio_mixer_ptt_mute(&mx, true, true, 0);    /* full duplex: never muted */
    CHECK(!mx.mute);
    audio_mixer_ptt_mute(&mx, true, false, 0);
    audio_mixer_ptt_mute(&mx, false, false, 0);  /* no delay: unmuted at once */
    CHECK(!mx.mute);
    audio_mixer_ptt_mute(&mx, false, false, 9);  /* not keyed before: delay armed but mute stays off */
    CHECK(!mx.mute);
}

static void peak_meter_window(void)
{
    setup(100, 20, 8, false, true);
    mx.sw.debug_levels = true;
    audio_mixer_tick(&mx, 1000, 0);
    audio_mixer_tick(&mx, 5000, 0);
    audio_mixer_tick(&mx, -9000, 0);
    for (unsigned i = 3; i < AUDIO_MIXER_PEAK_PERIOD - 1; ++i)
        audio_mixer_tick(&mx, 0, 0);
    CHECK_EQ_INT(0, mx.peak_reported);
    audio_mixer_tick(&mx, 7, 0);   /* window ends on this tick: the earlier maximum is reported */
    CHECK_EQ_INT(5000, mx.peak_reported);
    CHECK_EQ_INT(7, mx.peak_running);
}

static void silence_detector_runs_only_when_enabled(void)
{
    setup(100, 20, 8, false, true);
    audio_mixer_tick(&mx, 0x40000000, 0);
    CHECK_EQ_INT(0, mx.sildet.x_prev);
    audio_sildet_set(&mx.sildet, true, 90);
    audio_mixer_tick(&mx, 0x40000000, 0);
    CHECK_EQ_INT(0x40000000, mx.sildet.x_prev);
}

int main(void)
{
    RUN(tx_alaw_mono);
    RUN(tx_alaw_stereo_and_limits);
    RUN(tx_l16_stereo);
    RUN(tx_l12_mono_carries_odd_sample);
    RUN(tx_l12_stereo);
    RUN(tx_adpcm);
    RUN(tx_adpcm_overlong_packet_is_cut);
    RUN(tx_adpcm_mono_pairs);
    RUN(tx_without_buffer);
    RUN(tx_coding_zero_is_g711_and_latched);
    RUN(rx_alaw_mono);
    RUN(smooth_short_underrun_reverses_fade);
    RUN(smooth_missing_packet_preserves_audio_timing);
    RUN(noise_fill_decays_and_recovers);
    RUN(adapt_repeat_crossfades);
    RUN(smooth_finished_fade_survives_rate_change);
    RUN(smooth_rate_change_mid_ramp_stays_in_range);
    RUN(smooth_ramp_abandoned_by_plain_call);
    RUN(smooth_queue_release_mid_packet_fades_out);
    RUN(rx_queue_release_mid_packet_stops_reading);
    RUN(rx_frame_count_is_capped);
    RUN(rx_stereo_swap);
    RUN(rx_l16_and_l12_mono);
    RUN(rx_adpcm_headers_and_nibbles);
    RUN(loopback_all_codings);
    RUN(idle_pattern_when_tx_disabled);
    RUN(tone_and_speech_priorities);
    RUN(recorders);
    RUN(mute_and_tail);
    RUN(peak_meter_window);
    RUN(silence_detector_runs_only_when_enabled);
    return test_report("audio_mixer");
}
