/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Audio tick of the RRC-1258: RX decode from the RTP playout, source selection,
 * TX framing into the RTP buffers.
 *
 * One call of audio_mixer_tick() per audio frame; the I2S interrupt owns the call. */
#ifndef RRC_AUDIO_MIXER_H
#define RRC_AUDIO_MIXER_H

#include <stdbool.h>
#include <stdint.h>

#include "audio/adpcm.h"
#include "audio/audio_coding.h"
#include "audio/audio_dsp.h"
#include "rtp/rtp.h"
#include "util/log_line.h"

enum {
    AUDIO_MIXER_PEAK_PERIOD = 8000,         /* ticks per peak-meter window */
    AUDIO_MIXER_IDLE_TX_LEFT = 0x131300,    /* sent while the transmit path is disabled */
    AUDIO_MIXER_IDLE_TX_RIGHT = 0x212100,
    AUDIO_MIXER_FRAMES_RESET = 160,         /* power-up frame counters: a packet starts at once */
    AUDIO_MIXER_RX_CODING_RESET = 8,
    /* Smooth playout (rtp_set_smooth_playout): the received audio ramps linearly to silence and back over 2^shift frames,
     * 32 at 8 and 12 kHz, 64 at 16 and 24 kHz (2.7 to 4 ms); an empty queue is asked again after 1 ms. */
    AUDIO_MIXER_RAMP_SHIFT_LOW = 5,
    AUDIO_MIXER_RAMP_SHIFT_HIGH = 6,
    AUDIO_MIXER_RAMP_HIGH_FROM_KHZ = 16,
    /* audio_mixer_rx.ramp once the ramp has finished, and while none runs: above every ramp length, so a finished ramp
     * stays finished when the coding rate, and with it the length, changes. */
    AUDIO_MIXER_RAMP_DONE = 0xff
};

/* Output of the tone voices for this tick. */
struct audio_tone_mix {
    bool local_active;    /* voice 0 plays: replaces the speaker audio */
    int32_t local;
    bool remote_active;   /* voice 1 plays: replaces the transmitted audio */
    int32_t remote;
};

struct audio_mixer_hal {
    void *ctx;
    /* Next sample of the speech ring (A-law decoded, Q31), 0 when it is not playing. */
    int32_t (*speech_play)(void *ctx);
    /* Store a sample into the speech ring (when recording). */
    void (*speech_record)(void *ctx, int32_t sample);
    /* Advance both tone voices once and report them. NULL = no tones. */
    void (*tones_step)(void *ctx, struct audio_tone_mix *out);
    log_fn log;
};

/* Switches owned by the control code; they are read on every tick. */
struct audio_mixer_switches {
    bool stereo;
    bool play_to_dac;
    bool play_to_tx;
    bool record_mic;
    bool record_dac;
    bool rx_to_dac;
    bool tx_enabled;
    bool debug_levels;
    bool control_panel;  /* setting "Control panel" */
    bool channel_swap;   /* setting "Audio left/right ch swap" */
};

struct audio_mixer_tx {
    uint8_t *buf;            /* NULL: no buffer for this packet */
    uint16_t pos;            /* byte offset of the next sample in the data area */
    uint16_t frame;          /* frames written/counted in this packet */
    uint16_t frames;         /* frames per packet */
    uint16_t seq;
    uint8_t coding;          /* latched at packet start */
    struct adpcm_state enc[2];
    bool l12_held;
    int32_t l12_first;
    bool adpcm_held;
    uint8_t adpcm_first;
};

struct audio_mixer_rx {
    const uint8_t *data;     /* current frame, NULL = none */
    uint8_t epoch;           /* rtp_epoch() when `data` was taken: read the frame only while it is unchanged */
    uint16_t len;
    uint16_t pos;            /* byte offset of the next sample in the data area */
    uint16_t index;          /* frames consumed */
    uint16_t frames;         /* frames in the packet */
    uint8_t coding;
    bool stereo;
    struct adpcm_state dec[2];
    bool l12_held;
    int32_t l12_second;
    bool adpcm_held;
    uint8_t adpcm_second;
    int32_t l, r;            /* decoded pair of this tick */
    uint8_t ramp;            /* smooth playout: progress in 2^-shift steps, AUDIO_MIXER_RAMP_DONE at full */
    uint8_t ramp_source;    /* current RX source (silence, decoded frame or noise fill) */
    uint8_t rx_source;
    uint16_t noise_state;
    int32_t noise_level[2];  /* recent mean absolute sample level, in Q15 with 6 extra fractional bits */
    int32_t hold_l, hold_r;   /* output at the start of the ramp */
};

struct audio_mixer {
    struct audio_mixer_hal hal;
    struct rtp *rtp;
    const struct audio_coding *coding;
    struct audio_mixer_switches sw;
    struct audio_sildet sildet;

    int32_t in_l, in_r;      /* last input pair */
    int32_t out_l, out_r;    /* pair for the next DAC write */
    int32_t tx_l, tx_r;      /* pair for the packet */

    bool mute;               /* speaker muted around PTT */
    uint16_t mute_hold;      /* ticks left of the tail */

    uint16_t peak_countdown;
    int32_t peak_running;
    int32_t peak_reported;   /* largest left input (signed) of the last window */

    struct audio_mixer_tx tx;
    struct audio_mixer_rx rx;
};

void audio_mixer_init(struct audio_mixer *m, const struct audio_mixer_hal *hal, struct rtp *rtp,
                      const struct audio_coding *coding);

/* The audio tick: `in_l`/`in_r` are the words just read from the codec. The new output pair is
 * m->out_l/out_r. */
void audio_mixer_tick(struct audio_mixer *m, int32_t in_l, int32_t in_r);

/* Speaker mute around PTT. `off_delay` is the setting "PTT-off mute delay". */
void audio_mixer_ptt_mute(struct audio_mixer *m, bool ptt_keyed, bool full_duplex, uint16_t off_delay);

#endif
