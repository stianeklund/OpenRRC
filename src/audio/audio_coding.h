/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Audio coding selection. */
#ifndef RRC_AUDIO_CODING_H
#define RRC_AUDIO_CODING_H

#include <stdbool.h>
#include <stdint.h>
#include "util/log_line.h"

enum { AUDIO_CODING_BASE = 100 };       /* coding number = "Audio quality" index + 100 */
enum { AUDIO_PACKET_MS_MIN = 1, AUDIO_PACKET_MS_MAX = 40 };

struct audio_coding_hal {
    void *ctx;
    void (*set_sample_rate)(void *ctx, uint16_t hz);
    void (*apply_input_highpass)(void *ctx);
    /* Rate the codec is programmed to right now. Optional: NULL = the rate of the last selection. */
    uint16_t (*codec_rate)(void *ctx);
    /* Debug output for "audio: coding ..." and the unknown-coding error (one line each). Optional. */
    log_fn log;
    void *log_ctx;
};

struct audio_coding {
    struct audio_coding_hal hal;
    uint16_t sample_rate_hz;   /* current codec rate */
    uint8_t rate_khz;
    int16_t coding;            /* last valid coding number, 0 = none */
    bool unknown_coding_seen;  /* an invalid selection has been encountered */
    uint8_t packet_ms;
};

/* Sample rate (Hz) of a coding number, 0 if it is not a known coding. */
uint16_t audio_coding_rate(int coding);
/* Status-page display label for coding 100..113, NULL otherwise. */
const char *audio_coding_name(int coding);

void audio_coding_init(struct audio_coding *a, const struct audio_coding_hal *hal);

/* Select by "Audio quality" index. Returns the coding number or 0 if unknown. */
int audio_coding_select(struct audio_coding *a, int quality_index);

/* Packet size in ms, clamped to 1..40 (out of range = 40). */
void audio_coding_set_packet_ms(struct audio_coding *a, uint8_t ms);

#endif
