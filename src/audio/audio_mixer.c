/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Audio tick of the RRC-1258. */
#include "audio/audio_mixer.h"

#include <string.h>

enum { FRAME_STEREO_BIT = 0x01, CODING_MASK = 0x7f };

static bool room(uint16_t pos, unsigned bytes)
{
    return (unsigned)RTP_DATA_OFFSET + pos + bytes <= RTP_PKT_MAX;
}

static void log_text(struct audio_mixer *m, const char *text)
{
    if (m->hal.log != NULL)
        m->hal.log(m->hal.ctx, LOG_TAG(LOG_AUDIO, LOG_DEBUG), text);
}

/* ---- TX framing ---- */

static void tx_write_adpcm_header(const struct audio_mixer_tx *t, uint8_t *data, bool stereo)
{
    for (unsigned ch = 0; ch < (stereo ? 2u : 1u); ++ch) {
        data[ch * 3] = t->enc[ch].index;
        data[ch * 3 + 1] = (uint8_t)((uint32_t)t->enc[ch].predictor >> 8);
        data[ch * 3 + 2] = (uint8_t)t->enc[ch].predictor;
    }
}

static void tx_begin_packet(struct audio_mixer *m)
{
    struct audio_mixer_tx *t = &m->tx;
    bool stereo = m->sw.stereo;
    int coding = m->coding->coding != 0 ? m->coding->coding : AUDIO_MIXER_RX_CODING_RESET;

    t->pos = 0;
    t->frame = 0;
    t->buf = rtp_tx_acquire(m->rtp);
    ++t->seq;
    t->coding = (uint8_t)coding;
    if (t->buf == NULL)
        return;

    t->frames = (uint16_t)audio_dsp_frames_per_packet(coding, m->coding->packet_ms, m->coding->rate_khz, stereo);
    t->buf[1] = t->coding;
    t->buf[2] = (uint8_t)(t->seq >> 8);
    t->buf[3] = (uint8_t)t->seq;
    t->buf[12] = 0;
    t->buf[13] = stereo ? FRAME_STEREO_BIT : 0;
    t->buf[14] = (uint8_t)t->frames;
    t->buf[15] = (uint8_t)(t->frames >> 8);
    if (audio_dsp_format(coding) == AUDIO_FORMAT_ADPCM4) {
        tx_write_adpcm_header(t, &t->buf[RTP_DATA_OFFSET], stereo);
        t->pos = stereo ? 6 : 3;
    }
}

static void tx_store_alaw(struct audio_mixer_tx *t, int32_t l, int32_t r, bool stereo)
{
    unsigned n = stereo ? 2u : 1u;
    uint8_t *d = &t->buf[RTP_DATA_OFFSET + t->pos];

    if (!room(t->pos, n))
        return;
    d[0] = audio_alaw_encode(l);
    if (stereo)
        d[1] = audio_alaw_encode(r);
    t->pos = (uint16_t)(t->pos + n);
}

static void tx_store_l16(struct audio_mixer_tx *t, int32_t l, int32_t r, bool stereo)
{
    unsigned n = stereo ? 4u : 2u;
    uint8_t *d = &t->buf[RTP_DATA_OFFSET + t->pos];

    if (!room(t->pos, n))
        return;
    audio_l16_pack(d, l);
    if (stereo)
        audio_l16_pack(d + 2, r);
    t->pos = (uint16_t)(t->pos + n);
}

static void tx_store_l12(struct audio_mixer_tx *t, int32_t l, int32_t r, bool stereo)
{
    int32_t a = l, b = r;

    if (!stereo) {
        if (!t->l12_held) {
            t->l12_first = l;
            t->l12_held = true;
            return;
        }
        a = t->l12_first;
        b = l;
    }
    t->l12_held = false;
    if (!room(t->pos, 3))
        return;
    audio_l12_pack(&t->buf[RTP_DATA_OFFSET + t->pos], a, b);
    t->pos = (uint16_t)(t->pos + 3);
}

static void tx_store_adpcm(struct audio_mixer_tx *t, int32_t l, int32_t r, bool stereo)
{
    uint8_t low, high;

    if (stereo) {
        low = adpcm_encode(&t->enc[0], (int16_t)(l >> 16));
        high = adpcm_encode(&t->enc[1], (int16_t)(r >> 16));
    } else if (!t->adpcm_held) {
        t->adpcm_first = adpcm_encode(&t->enc[0], (int16_t)(l >> 16));
        t->adpcm_held = true;
        return;
    } else {
        low = t->adpcm_first;
        high = adpcm_encode(&t->enc[0], (int16_t)(l >> 16));
    }
    t->adpcm_held = false;
    if (!room(t->pos, 1))
        return;
    t->buf[RTP_DATA_OFFSET + t->pos] = (uint8_t)((low & 0x0fu) | ((unsigned)high << 4));
    t->pos = (uint16_t)(t->pos + 1);
}

static void tx_step(struct audio_mixer *m)
{
    struct audio_mixer_tx *t = &m->tx;
    bool stereo = m->sw.stereo;

    if (t->frames <= t->frame)
        tx_begin_packet(m);
    if (t->buf != NULL) {
        switch (audio_dsp_format(t->coding)) {
        case AUDIO_FORMAT_L16:
            tx_store_l16(t, m->tx_l, m->tx_r, stereo);
            break;
        case AUDIO_FORMAT_L12:
            tx_store_l12(t, m->tx_l, m->tx_r, stereo);
            break;
        case AUDIO_FORMAT_ADPCM4:
            tx_store_adpcm(t, m->tx_l, m->tx_r, stereo);
            break;
        default:
            tx_store_alaw(t, m->tx_l, m->tx_r, stereo);
            break;
        }
    }
    ++t->frame;
}

/* ---- RX decode ---- */

/* Bytes of data area left from `pos`. */
static unsigned rx_avail(const struct audio_mixer_rx *x)
{
    unsigned used = (unsigned)RTP_DATA_OFFSET + x->pos;
    return x->len > used ? x->len - used : 0;
}

static int32_t adpcm_sample(struct adpcm_state *s, uint8_t code)
{
    return (int32_t)((uint32_t)(uint16_t)adpcm_decode(s, code) << 16);
}

static void rx_decode_alaw(struct audio_mixer_rx *x)
{
    unsigned n = x->stereo ? 2u : 1u;
    const uint8_t *d = &x->data[RTP_DATA_OFFSET + x->pos];

    if (rx_avail(x) < n) {
        x->l = x->r = 0;
        return;
    }
    x->l = (int32_t)((uint32_t)(uint16_t)audio_alaw_decode(d[0]) << 16);
    if (x->stereo)
        x->r = (int32_t)((uint32_t)(uint16_t)audio_alaw_decode(d[1]) << 16);
    x->pos = (uint16_t)(x->pos + n);
}

static void rx_decode_l16(struct audio_mixer_rx *x)
{
    unsigned n = x->stereo ? 4u : 2u;
    const uint8_t *d = &x->data[RTP_DATA_OFFSET + x->pos];

    if (rx_avail(x) < n) {
        x->l = x->r = 0;
        return;
    }
    x->l = audio_l16_unpack(d);
    if (x->stereo)
        x->r = audio_l16_unpack(d + 2);
    x->pos = (uint16_t)(x->pos + n);
}

static void rx_decode_l12(struct audio_mixer_rx *x)
{
    int32_t a, b;

    if (x->l12_held) {
        x->l12_held = false;
        x->l = x->l12_second;
        return;
    }
    if (rx_avail(x) < 3) {
        x->l = x->r = 0;
        return;
    }
    audio_l12_unpack(&x->data[RTP_DATA_OFFSET + x->pos], &a, &b);
    x->pos = (uint16_t)(x->pos + 3);
    x->l = a;
    if (x->stereo) {
        x->r = b;
    } else {
        x->l12_second = b;
        x->l12_held = true;
    }
}

static void rx_decode_adpcm(struct audio_mixer_rx *x)
{
    uint8_t byte;

    if (x->adpcm_held) {
        x->adpcm_held = false;
        x->l = adpcm_sample(&x->dec[0], x->adpcm_second);
        return;
    }
    if (rx_avail(x) < 1) {
        x->l = x->r = 0;
        return;
    }
    byte = x->data[RTP_DATA_OFFSET + x->pos];
    x->pos = (uint16_t)(x->pos + 1);
    x->l = adpcm_sample(&x->dec[0], byte & 0x0fu);
    if (x->stereo) {
        x->r = adpcm_sample(&x->dec[1], (uint8_t)(byte >> 4));
    } else {
        x->adpcm_second = (uint8_t)(byte >> 4);
        x->adpcm_held = true;
    }
}

static void rx_fetch(struct audio_mixer *m)
{
    struct audio_mixer_rx *x = &m->rx;
    struct rtp_frame f;
    unsigned coding;

    x->index = 0;
    x->pos = 0;
    x->data = NULL;
    if (!rtp_playout_next(m->rtp, &f) || f.len < RTP_DATA_OFFSET)
        return;

    x->data = f.data;
    x->len = f.len;
    x->stereo = (f.data[13] & FRAME_STEREO_BIT) != 0;
    coding = f.data[1] & CODING_MASK;
    if (coding != x->coding) {
        /* "\naudio: rx coding %i\n", formatted by hand: this runs in the I2S interrupt, where snprintf would take about 450 bytes of
         * IRQ stack. `coding` is CODING_MASK-limited, at most three digits. */
        char text[24] = "\naudio: rx coding ";
        size_t n = 18;
        if (coding >= 100u) text[n++] = (char)('0' + coding / 100u);
        if (coding >= 10u) text[n++] = (char)('0' + coding / 10u % 10u);
        text[n++] = (char)('0' + coding % 10u);
        text[n++] = '\n';
        text[n] = '\0';
        x->coding = (uint8_t)coding;
        log_text(m, text);
    }
    x->frames = (uint16_t)audio_dsp_frames_per_packet((int)coding, (unsigned)(f.data[14] | (f.data[15] << 8)), 1,
                                                      x->stereo);
    if (audio_dsp_format((int)coding) == AUDIO_FORMAT_ADPCM4) {
        unsigned channels = x->stereo ? 2u : 1u;
        if (rx_avail(x) >= channels * 3) {
            for (unsigned ch = 0; ch < channels; ++ch) {
                const uint8_t *h = &f.data[RTP_DATA_OFFSET + ch * 3];
                adpcm_set_state(&x->dec[ch], h[0], (int16_t)(uint16_t)((h[1] << 8) | h[2]));
            }
        }
        x->pos = (uint16_t)(channels * 3);
    }
}

static void rx_step(struct audio_mixer *m)
{
    struct audio_mixer_rx *x = &m->rx;

    if (x->data != NULL && x->index < x->frames) {
        switch (audio_dsp_format(x->coding)) {
        case AUDIO_FORMAT_L16:
            rx_decode_l16(x);
            break;
        case AUDIO_FORMAT_L12:
            rx_decode_l12(x);
            break;
        case AUDIO_FORMAT_ADPCM4:
            rx_decode_adpcm(x);
            break;
        default:
            rx_decode_alaw(x);
            break;
        }
    } else {
        x->l = 0;
        x->r = 0;
    }
    ++x->index;
    if (x->frames <= x->index)
        rx_fetch(m);
}

/* ---- source selection ---- */

static void select_sources(struct audio_mixer *m, const struct audio_tone_mix *tone)
{
    const struct audio_mixer_switches *sw = &m->sw;
    int32_t play = 0;

    if ((sw->play_to_tx || sw->play_to_dac) && m->hal.speech_play != NULL)
        play = m->hal.speech_play(m->hal.ctx);
    m->out_l = play;

    if (sw->tx_enabled) {
        if (!tone->remote_active) {
            m->tx_l = play;
            if (!sw->play_to_tx) {
                m->tx_l = m->in_l;
                m->tx_r = m->in_r;
            }
        } else {
            m->tx_l = tone->remote;
            m->tx_r = tone->remote;
        }
    } else {
        m->tx_l = AUDIO_MIXER_IDLE_TX_LEFT;
        m->tx_r = AUDIO_MIXER_IDLE_TX_RIGHT;
    }

    if (tone->local_active) {
        m->out_l = tone->local;
        m->out_r = tone->local;
    } else if (sw->play_to_dac) {
        /* out_l is the speech sample; out_r keeps its previous value */
    } else if (m->mute) {
        m->out_l = 0;
        if (m->mute_hold != 0) {
            --m->mute_hold;
            if (m->mute_hold == 0)
                m->mute = false;
        }
    } else if (sw->rx_to_dac) {
        if (!m->rx.stereo) {
            m->out_l = m->rx.l;
            m->out_r = m->rx.l;
        } else if (sw->control_panel && sw->channel_swap) {
            m->out_l = m->rx.r;
            m->out_r = m->rx.l;
        } else {
            m->out_l = m->rx.l;
            m->out_r = m->rx.r;
        }
    } else {
        m->out_l = 0;
        m->out_r = 0;
    }
}

static void peak_meter(struct audio_mixer *m)
{
    --m->peak_countdown;
    if (m->peak_countdown == 0) {
        m->peak_reported = m->peak_running;
        m->peak_running = 0;
        m->peak_countdown = AUDIO_MIXER_PEAK_PERIOD;
    }
    if (m->peak_running < m->in_l)
        m->peak_running = m->in_l;
}

/* ---- public ---- */

void audio_mixer_init(struct audio_mixer *m, const struct audio_mixer_hal *hal, struct rtp *rtp,
                      const struct audio_coding *coding)
{
    memset(m, 0, sizeof *m);
    m->hal = *hal;
    m->rtp = rtp;
    m->coding = coding;
    audio_sildet_init(&m->sildet);
    m->peak_countdown = AUDIO_MIXER_PEAK_PERIOD;
    m->tx.frame = AUDIO_MIXER_FRAMES_RESET;
    m->tx.frames = AUDIO_MIXER_FRAMES_RESET;
    m->rx.index = AUDIO_MIXER_FRAMES_RESET;
    m->rx.frames = AUDIO_MIXER_FRAMES_RESET;
    m->rx.coding = AUDIO_MIXER_RX_CODING_RESET;
    adpcm_init(&m->tx.enc[0]);
    adpcm_init(&m->tx.enc[1]);
    adpcm_init(&m->rx.dec[0]);
    adpcm_init(&m->rx.dec[1]);
}

void audio_mixer_tick(struct audio_mixer *m, int32_t in_l, int32_t in_r)
{
    struct audio_tone_mix tone = {false, 0, false, 0};

    m->in_l = in_l;
    m->in_r = in_r;

    rx_step(m);
    if (m->hal.tones_step != NULL)
        m->hal.tones_step(m->hal.ctx, &tone);
    if (m->sw.debug_levels)
        peak_meter(m);
    if (m->sildet.enabled)
        audio_sildet_step(&m->sildet, in_l);
    if (m->sw.record_mic && m->hal.speech_record != NULL)
        m->hal.speech_record(m->hal.ctx, in_l);

    select_sources(m, &tone);

    if (m->sw.record_dac && m->hal.speech_record != NULL)
        m->hal.speech_record(m->hal.ctx, m->out_l);
    tx_step(m);
}

void audio_mixer_ptt_mute(struct audio_mixer *m, bool ptt_keyed, bool full_duplex, uint16_t off_delay)
{
    if (full_duplex) {
        m->mute = false;
        return;
    }
    if (ptt_keyed) {
        m->mute_hold = 0;
        m->mute = true;
        return;
    }
    if (off_delay == 0)
        m->mute = false;
    else
        m->mute_hold = (uint16_t)(off_delay << 3);
}
