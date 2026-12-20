/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "io/spi_expander.h"

static void write_reg(const struct spi_expander *e, uint8_t reg, uint8_t value)
{
    uint8_t frame[SPI_EXPANDER_FRAME_LEN] = { SPI_EXPANDER_WRITE, reg, value };

    e->hal.transfer(e->hal.ctx, frame);
}

static uint8_t read_gpio_a(struct spi_expander *e)
{
    uint8_t frame[SPI_EXPANDER_FRAME_LEN] = { SPI_EXPANDER_READ, SPI_EXPANDER_REG_GPIOA, 0 };

    e->hal.transfer(e->hal.ctx, frame);
    e->last_read_a = frame[2];
    return frame[2];
}

uint8_t spi_expander_start(struct spi_expander *e, const struct spi_expander_hal *hal)
{
    uint8_t sense;

    e->hal = *hal;
    write_reg(e, SPI_EXPANDER_REG_GPIOA, SPI_EXPANDER_PROBE_GPIOA);
    write_reg(e, SPI_EXPANDER_REG_IODIRA, SPI_EXPANDER_PROBE_IODIRA);
    sense = (uint8_t)(read_gpio_a(e) & SPI_EXPANDER_SENSE_MASK);
    write_reg(e, SPI_EXPANDER_REG_GPIOA, SPI_EXPANDER_RUN_GPIOA);
    write_reg(e, SPI_EXPANDER_REG_IODIRA, SPI_EXPANDER_RUN_IODIRA);
    write_reg(e, SPI_EXPANDER_REG_IODIRB, SPI_EXPANDER_RUN_IODIRB);
    e->shadow_a = SPI_EXPANDER_SHADOW_A;
    e->shadow_b = SPI_EXPANDER_SHADOW_B;
    write_reg(e, SPI_EXPANDER_REG_GPIOA, e->shadow_a);
    write_reg(e, SPI_EXPANDER_REG_GPIOB, e->shadow_b);
    (void)read_gpio_a(e);
    return sense;
}
