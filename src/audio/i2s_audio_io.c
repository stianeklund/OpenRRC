/* SPDX-License-Identifier: GPL-3.0-or-later */
/* I2S codec sample path. */
#include "audio/i2s_audio_io.h"

void i2s_audio_init(struct i2s_audio_io *io, const struct i2s_audio_hal *hal, struct audio_mixer *mixer)
{
    io->hal = *hal;
    io->mixer = mixer;
}

void i2s_audio_isr(struct i2s_audio_io *io)
{
    const struct i2s_audio_hal *h = &io->hal;

    if (h->rx_pending(h->ctx)) {
        int32_t in_l = (int32_t)h->rx_read(h->ctx);
        int32_t in_r = (int32_t)h->rx_read(h->ctx);

        /* The pair written now was produced by the previous tick. */
        h->tx_write(h->ctx, (uint32_t)io->mixer->out_l);
        h->tx_write(h->ctx, (uint32_t)io->mixer->out_r);
        audio_mixer_tick(io->mixer, in_l, in_r);
    }
    h->irq_end(h->ctx);
}

bool i2s_audio_start(struct i2s_audio_io *io)
{
    const struct i2s_audio_hal *h = &io->hal;

    (void)h->step(h->ctx, I2S_STEP_POWER_ON);
    (void)h->step(h->ctx, I2S_STEP_IRQ_OFF);
    (void)h->step(h->ctx, I2S_STEP_FORMAT);
    if (!h->step(h->ctx, I2S_STEP_INSTALL_ISR))
        return false;
    (void)h->step(h->ctx, I2S_STEP_RELEASE);
    (void)h->step(h->ctx, I2S_STEP_IRQ_ON);
    (void)h->step(h->ctx, I2S_STEP_MCLK_ON);
    return true;
}

void i2s_audio_stop(struct i2s_audio_io *io)
{
    const struct i2s_audio_hal *h = &io->hal;

    (void)h->step(h->ctx, I2S_STEP_MCLK_OFF);
    (void)h->step(h->ctx, I2S_STEP_IRQ_OFF);
    (void)h->step(h->ctx, I2S_STEP_HOLD);
    (void)h->step(h->ctx, I2S_STEP_POWER_OFF);
}

void i2s_audio_set_irq_enabled(struct i2s_audio_io *io, bool enabled)
{
    (void)io->hal.step(io->hal.ctx, enabled ? I2S_STEP_VIC_ENABLE : I2S_STEP_VIC_DISABLE);
}

bool spi0_cs_line(unsigned select, uint8_t board_rev, struct spi0_cs_line *out)
{
    bool new_board = board_rev > 3;

    switch (select) {
    case SPI0_SELECT_A:
        *out = new_board ? (struct spi0_cs_line){1, 3, 0x04} : (struct spi0_cs_line){0, 0, 0x01};
        return true;
    case SPI0_SELECT_FLASH:
        *out = new_board ? (struct spi0_cs_line){1, 2, 0x10} : (struct spi0_cs_line){0, 0, 0x02};
        return true;
    case SPI0_SELECT_B:
        *out = (struct spi0_cs_line){1, 2, 0x20};
        return true;
    default:
        return false;
    }
}
