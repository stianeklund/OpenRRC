/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Speech record / play through the serial flash. */
#include "audio/speech.h"

#include <string.h>

#include "audio/audio_dsp.h"
#include "util/fmt.h"

static void log_line(const struct speech *s, const char *text)
{
    if (s->hal.log != NULL)
        s->hal.log(s->hal.ctx, LOG_TAG(LOG_AUDIO, LOG_DEBUG), text);
}

static void mask_audio(const struct speech *s, bool masked)
{
    if (s->hal.audio_irq_mask != NULL)
        s->hal.audio_irq_mask(s->hal.ctx, masked);
}

void speech_init(struct speech *s, struct spi_flash *flash, const struct speech_hal *hal)
{
    memset(s, 0, sizeof *s);
    s->flash = flash;
    s->hal = *hal;
}

uint8_t speech_mode(const struct speech *s)
{
    return s->mode;
}

uint32_t speech_stop(struct speech *s)
{
    if (s->mode == SPEECH_IDLE)
        return s->addr;
    char text[SPEECH_LOG_MAX];
    fmt_snprintf(text, sizeof text, "speech: stopped at 0x%x\n", (unsigned)s->addr);
    log_line(s, text);
    if (s->mode == SPEECH_RECORD) {
        spi_flash_write_disable(s->flash);
        spi_flash_write_status(s->flash, SPI_FLASH_PROTECT_ALL);
    }
    s->mode = SPEECH_IDLE;
    return s->addr;
}

bool speech_pump(struct speech *s)
{
    if (s->mode == SPEECH_PLAY) {
        if (s->addr >= s->end) {
            speech_stop(s);
            return true;
        }
        if (s->fill > SPEECH_PLAY_BLOCK - 1)
            return true;
        spi_flash_read(s->flash, s->addr, &s->ring[s->write_index], SPEECH_PLAY_BLOCK);
        s->addr += SPEECH_PLAY_BLOCK;
        s->write_index = (uint8_t)((s->write_index + SPEECH_PLAY_BLOCK) & (SPEECH_RING_SIZE - 1));
        mask_audio(s, true);
        s->fill = (uint8_t)(s->fill + SPEECH_PLAY_BLOCK);
        mask_audio(s, false);
        return true;
    }
    if (s->mode != SPEECH_RECORD)
        return false;
    if (s->addr >= s->end) {
        speech_stop(s);
        return true;
    }
    if (!spi_flash_busy(s->flash) && s->fill >= SPEECH_RECORD_MIN_FILL) {
        spi_flash_program_byte(s->flash, s->addr, s->ring[s->read_index]);
        s->read_index = (uint8_t)((s->read_index + 1u) & (SPEECH_RING_SIZE - 1));
        s->addr += 1;
        mask_audio(s, true);
        --s->fill;
        mask_audio(s, false);
    }
    return true;
}

void speech_start(struct speech *s, uint8_t mode, uint32_t start, uint32_t end)
{
    s->write_index = 0;
    s->read_index = 0;
    s->mode = SPEECH_IDLE;
    s->fill = 0;
    s->addr = start;
    s->end = end;

    char text[SPEECH_LOG_MAX];
    if (mode != SPEECH_RECORD) {
        fmt_snprintf(text, sizeof text, "speech: playing 0x%x to 0x%x\n", (unsigned)start, (unsigned)end);
        log_line(s, text);
        s->mode = mode;
        speech_pump(s);
        speech_pump(s);
        return;
    }
    fmt_snprintf(text, sizeof text, "speech: recording 0x%x to 0x%x\n", (unsigned)start, (unsigned)end);
    log_line(s, text);
    spi_flash_write_status(s->flash, SPI_FLASH_PROTECT_NONE);
    for (uint32_t sector = start; sector < end; sector += SPI_FLASH_SECTOR_SIZE) {
        spi_flash_erase_sector(s->flash, sector);
        spi_flash_wait_ready(s->flash);
    }
    s->mode = SPEECH_RECORD;
}

void speech_record_sample(struct speech *s, int32_t sample)
{
    if (s->mode != SPEECH_RECORD || s->fill >= SPEECH_RING_SIZE)
        return;
    s->ring[s->write_index] = audio_alaw_encode(sample);
    s->write_index = (uint8_t)((s->write_index + 1u) & (SPEECH_RING_SIZE - 1));
    ++s->fill;
}

int32_t speech_play_sample(struct speech *s)
{
    if (s->mode != SPEECH_PLAY || s->fill == 0)
        return 0;
    uint8_t code = s->ring[s->read_index];
    s->read_index = (uint8_t)((s->read_index + 1u) & (SPEECH_RING_SIZE - 1));
    --s->fill;
    return (int32_t)((uint32_t)(uint16_t)audio_alaw_decode(code) << 16);
}

void speech_hal_record(void *ctx, int32_t sample)
{
    speech_record_sample((struct speech *)ctx, sample);
}

int32_t speech_hal_play(void *ctx)
{
    return speech_play_sample((struct speech *)ctx);
}
