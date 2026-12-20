/* SPDX-License-Identifier: GPL-3.0-or-later */
/* I2S codec sample path of the RRC-1258: interrupt body, bring-up sequence and the SPI0 chip-select
 * decode of the same address range.
 * No register access here: the platform supplies the accessors. */
#ifndef RRC_I2S_AUDIO_IO_H
#define RRC_I2S_AUDIO_IO_H

#include <stdbool.h>
#include <stdint.h>

#include "audio/audio_mixer.h"

/* Hardware actions, executed by the platform in the order i2s_audio_start/stop issue them. */
enum i2s_hw_step {
    I2S_STEP_POWER_ON,      /* peripheral clock divider and power bit */
    I2S_STEP_POWER_OFF,
    I2S_STEP_IRQ_OFF,       /* no I2S interrupt source */
    I2S_STEP_IRQ_ON,        /* receive interrupt, FIFO trigger depth 1 (tx depth 8) */
    I2S_STEP_FORMAT,        /* slave, stereo, 32-bit words, stopped and in reset */
    I2S_STEP_HOLD,          /* stop + reset both directions */
    I2S_STEP_RELEASE,       /* leave stop and reset */
    I2S_STEP_INSTALL_ISR,   /* vector slot 31; returns false when no slot could be installed */
    I2S_STEP_MCLK_ON,       /* codec master clock (timer toggle output) */
    I2S_STEP_MCLK_OFF,
    I2S_STEP_VIC_ENABLE,    /* unmask / mask the I2S source in the interrupt controller */
    I2S_STEP_VIC_DISABLE
};

struct i2s_audio_hal {
    void *ctx;
    bool (*rx_pending)(void *ctx);         /* I2S_STATE bit 0 */
    uint32_t (*rx_read)(void *ctx);        /* I2S_RXFIFO */
    void (*tx_write)(void *ctx, uint32_t word);   /* I2S_TXFIFO */
    void (*irq_end)(void *ctx);            /* VIC_Address = 0 */
    bool (*step)(void *ctx, enum i2s_hw_step step);
};

struct i2s_audio_io {
    struct i2s_audio_hal hal;
    struct audio_mixer *mixer;
};

void i2s_audio_init(struct i2s_audio_io *io, const struct i2s_audio_hal *hal, struct audio_mixer *mixer);

/* Body of the I2S interrupt service routine. */
void i2s_audio_isr(struct i2s_audio_io *io);

/* Start / stop of the I2S path. start returns false if the interrupt could not be installed. */
bool i2s_audio_start(struct i2s_audio_io *io);
void i2s_audio_stop(struct i2s_audio_io *io);

/* Unmask (true) or mask (false) the I2S interrupt. */
void i2s_audio_set_irq_enabled(struct i2s_audio_io *io, bool enabled);

/* ---- SPI0 chip select ---- */

enum { SPI0_SELECT_A = 1, SPI0_SELECT_FLASH = 2, SPI0_SELECT_B = 4 };

struct spi0_cs_line {
    uint8_t gpio_port;   /* 0 or 1 */
    uint8_t byte_lane;   /* byte of the 32-bit FIO register (0..3) */
    uint8_t mask;        /* pin within the lane */
};

/* False for select codes that have no chip select line. Chip select is active low. */
bool spi0_cs_line(unsigned select, uint8_t board_rev, struct spi0_cs_line *out);

#endif
