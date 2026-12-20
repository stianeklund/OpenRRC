/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Speech record / play through the serial flash.
 *
 * A 16 byte ring decouples the audio interrupt from the flash: while recording the audio tick
 * pushes A-law bytes in and `speech_pump()` programs them into the flash; while playing,
 * `speech_pump()` refills the ring with 8 bytes from the flash and the audio tick pops them.
 * OpenRRC has no caller of `speech_start`, `speech_pump` or the state getter yet; the mixer
 * reaches the record and play hooks, which stay idle. The module is complete so that a
 * port can use the recorder (for example for announcements). */
#ifndef RRC_AUDIO_SPEECH_H
#define RRC_AUDIO_SPEECH_H

#include <stdbool.h>
#include <stdint.h>

#include "io/spi_flash.h"
#include "util/log_line.h"

enum {
    SPEECH_RING_SIZE = 16,
    SPEECH_PLAY_BLOCK = 8,            /* bytes read from the flash per refill */
    SPEECH_RECORD_MIN_FILL = 2,       /* the writer keeps the newest byte in the ring */
    SPEECH_LOG_MAX = 48
};

enum speech_mode {
    SPEECH_IDLE = 0,
    SPEECH_PLAY = 1,
    SPEECH_RECORD = 2
};

struct speech_hal {
    void *ctx;
    /* Mask (true) / unmask (false) the audio interrupt around updates of the ring fill count
     * (on the LPC2387: the I2S bit in VICIntEnClr / VICIntEnable). May be NULL when the pump and the
     * audio tick cannot preempt each other. */
    void (*audio_irq_mask)(void *ctx, bool masked);
    log_fn log;   /* may be NULL */
};

struct speech {
    struct spi_flash *flash;
    struct speech_hal hal;
    uint8_t mode;               /* enum speech_mode; other values stay inert */
    uint8_t fill;               /* bytes in the ring */
    uint8_t write_index;
    uint8_t read_index;
    uint8_t ring[SPEECH_RING_SIZE];
    uint32_t addr;              /* next flash address */
    uint32_t end;               /* first address not used */
};

void speech_init(struct speech *s, struct spi_flash *flash, const struct speech_hal *hal);

/* Play: log and prefill the ring. Record: unprotect the flash, erase every 4 KB
 * sector from `start` while it is below `end`, then record. Any other mode value is stored and
 * leaves the pump idle. */
void speech_start(struct speech *s, uint8_t mode, uint32_t start, uint32_t end);

/* End the session (re-protect the flash after a recording). Returns the address
 * reached. */
uint32_t speech_stop(struct speech *s);

/* One pump step from the main loop. Returns false when no session is active. */
bool speech_pump(struct speech *s);

uint8_t speech_mode(const struct speech *s);        /* the session mode */

/* Audio tick side. */
void speech_record_sample(struct speech *s, int32_t sample);   /* sample: Q31 */
int32_t speech_play_sample(struct speech *s);                  /* Q31, 0 when nothing is playing */

/* Bindings for struct audio_mixer_hal.speech_record / speech_play. */
void speech_hal_record(void *ctx, int32_t sample);
int32_t speech_hal_play(void *ctx);

#endif
