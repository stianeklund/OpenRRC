/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Two-voice tone synthesiser of the RRC-1258: signalling tones, keyer sidetone and the console
 * test tones.
 *
 * A voice plays up to 16 steps (frequency, attenuation, duration). `tone_voices_step()` is called
 * once per audio frame from the mixer tick and yields one sample per voice. Slot 0 is the local
 * (speaker) voice, slot 1 the remote voice that is mixed into the transmit path. */
#ifndef RRC_AUDIO_TONE_VOICE_H
#define RRC_AUDIO_TONE_VOICE_H

#include <stdbool.h>
#include <stdint.h>

#include "audio/audio_control.h"
#include "audio/audio_mixer.h"

enum {
    TONE_SLOT_COUNT = 2,
    TONE_SLOT_LOCAL = 0,
    TONE_SLOT_REMOTE = 1,
    TONE_VOICE_STEPS_MAX = AUDIO_TONE_NOTES_MAX,
    TONE_COS_POINTS = 129,         /* one period in 128 cells plus the closing point */
    TONE_PHASE_PERIOD = 32000,     /* phase units per period */
    TONE_PHASE_PER_CELL = 250,     /* TONE_PHASE_PERIOD / 128 */
    TONE_RAMP_MS = 5,              /* fade length at the start and the end of a step */
    TONE_DEFAULT_RATE_KHZ = 8
};

struct tone_voice {
    bool active;                     /* voice flag */
    uint16_t count;                  /* steps loaded */
    uint16_t index;                  /* next step to start */
    uint8_t level[TONE_VOICE_STEPS_MAX];        /* attenuation in dB, index into the gain table */
    uint16_t freq_hz[TONE_VOICE_STEPS_MAX];
    uint16_t duration_ms[TONE_VOICE_STEPS_MAX];
    uint32_t remaining;              /* samples left in the running step */
    uint16_t phase_step;             /* phase units added per sample */
    uint16_t phase;                  /* 0..TONE_PHASE_PERIOD-1 */
    uint16_t level_now;              /* attenuation of the running step */
    uint32_t cell;                   /* table cell of the last sample */
    uint32_t cell_frac;              /* position inside the cell, 0..249 */
    bool hold;                       /* release requested: the voice is fading out */
    uint8_t fade_in;                 /* samples of fade-in still to apply */
    uint8_t fade_out;                /* samples of fade-out still to apply */
    uint8_t ramp;                    /* fade length in samples = 5 ms */
    int32_t ramp_unit;               /* 2^31 / ramp: the fade gain of one sample, set with ramp */
    int32_t out;                     /* latest sample, Q31 */
};

struct tone_voices {
    struct tone_voice voice[TONE_SLOT_COUNT];
    bool local_active;               /* lags the voice flag by one tick on stop */
    bool remote_active;
    uint8_t rate_khz;                /* current codec rate in kHz */
};

void tone_voices_init(struct tone_voices *t);

/* Load up to 16 steps and start the voice. Restarts a running voice. */
void tone_voices_start(struct tone_voices *t, unsigned slot, const struct audio_tone_note *notes, unsigned count);

/* Silence and clear one voice. */
void tone_voices_stop(struct tone_voices *t, unsigned slot);

/* Shorten the running step so that it ends within `ms`. */
void tone_voices_limit(struct tone_voices *t, unsigned slot, uint16_t ms);

/* Set (true) or clear (false) the release flag. Setting restarts the fade-out,
 * clearing restarts the fade-in. */
void tone_voices_hold(struct tone_voices *t, unsigned slot, bool hold);

/* Keyer sidetone release: cut the running step `ms` from now and fade out (limit + hold). */
void tone_voices_release(struct tone_voices *t, unsigned slot, uint16_t ms);

/* True while the voice runs. */
bool tone_voices_playing(const struct tone_voices *t, unsigned slot);

/* Advance both voices by one sample. */
void tone_voices_step(struct tone_voices *t, struct audio_tone_mix *out);

/* phase / TONE_PHASE_PER_CELL without a divide, for phase below 32768; exported for the test. */
uint32_t tone_phase_cell(uint32_t phase);

/* The interpolation table, round(32767 * cos(2 * pi * i / 128)) in Q15; exported for the test. */
int16_t tone_cos_q15(unsigned cell);

#endif
