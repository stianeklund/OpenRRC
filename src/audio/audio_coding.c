/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "audio_coding.h"
#include "util/fmt.h"

#include <string.h>

uint16_t audio_coding_rate(int coding)
{
    switch (coding) {
    case 8: case 100: case 101: case 102: case 112:
        return 8000;
    case 103: case 104: case 105:
        return 12000;
    case 106: case 107: case 108: case 113:
        return 16000;
    case 109: case 110: case 111:
        return 24000;
    default:
        return 0;
    }
}

const char *audio_coding_name(int coding)
{
    static const char *const NAMES[] = {
        "0 - alaw 8 kHz",
        "1 - Linear 12 bits 8 kHz",
        "2 - Linear 16 bits 8 kHz",
        "3 - alaw 12 kHz",
        "4 - Linear 12 bits 12 kHz",
        "5 - Linear 16 bits 12 kHz",
        "6 - alaw 16 kHz",
        "7 - Linear 12 bits 16 kHz",
        "8 - Linear 16 bits 16 kHz",
        "9 - alaw 24 kHz",
        "10 - Linear 12 bits 24 kHz",
        "11 - Linear 16 bits 24 kHz",
        "12 - IMA ADPCM 4 bits 8 kHz",
        "13 - IMA ADPCM 4 bits 16 kHz",
    };

    if (coding < AUDIO_CODING_BASE || coding >= AUDIO_CODING_BASE + (int)(sizeof NAMES / sizeof NAMES[0]))
        return NULL;
    return NAMES[coding - AUDIO_CODING_BASE];
}

static void say(const struct audio_coding *a, const char *line)
{
    if (a->hal.log != NULL)
        a->hal.log(a->hal.log_ctx, LOG_TAG(LOG_AUDIO, LOG_DEBUG), line);
}

void audio_coding_init(struct audio_coding *a, const struct audio_coding_hal *hal)
{
    memset(a, 0, sizeof *a);
    a->hal = *hal;
    a->packet_ms = AUDIO_PACKET_MS_MAX;
}

int audio_coding_select(struct audio_coding *a, int quality_index)
{
    int coding = (int16_t)(quality_index + AUDIO_CODING_BASE);
    uint16_t rate = audio_coding_rate(coding);
    if (rate == 0) {
        a->unknown_coding_seen = true;
        say(a, "audio: unknown audio coding, not changed");
        return 0;
    }
    const uint16_t current = a->hal.codec_rate != NULL ? a->hal.codec_rate(a->hal.ctx) : a->sample_rate_hz;
    if (current != rate)
        a->hal.set_sample_rate(a->hal.ctx, rate);
    a->sample_rate_hz = rate;
    a->rate_khz = (uint8_t)(rate / 1000);
    a->coding = (int16_t)coding;
    char line[48];
    (void)fmt_snprintf(line, sizeof line, "audio: coding %i, %i kHz", coding, (int)a->rate_khz);
    say(a, line);
    a->hal.apply_input_highpass(a->hal.ctx);
    return coding;
}

void audio_coding_set_packet_ms(struct audio_coding *a, uint8_t ms)
{
    a->packet_ms = (ms < AUDIO_PACKET_MS_MIN || ms > AUDIO_PACKET_MS_MAX) ? AUDIO_PACKET_MS_MAX : ms;
}
