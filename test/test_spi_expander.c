/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Frame sequence of the I/O expander. */
#include <stdint.h>
#include <string.h>

#include "io/spi_expander.h"
#include "test.h"

struct fake {
    uint8_t frames[16][3];
    unsigned count;
    uint8_t gpio_a;
};

static void transfer(void *ctx, uint8_t frame[3])
{
    struct fake *f = ctx;

    if (f->count < 16)
        memcpy(f->frames[f->count], frame, 3);
    ++f->count;
    if (frame[0] == SPI_EXPANDER_READ)
        frame[2] = f->gpio_a;
}

static void test_sequence_matches_reference(void)
{
    static const uint8_t expected[10][3] = {
        { 0x40, 0x12, 0xe4 }, { 0x40, 0x00, 0xe4 }, { 0x41, 0x12, 0x00 }, { 0x40, 0x12, 0xa4 }, { 0x40, 0x00, 0xa4 },
        { 0x40, 0x01, 0x00 }, { 0x40, 0x12, 0x09 }, { 0x40, 0x13, 0xe0 }, { 0x41, 0x12, 0x00 },
    };
    struct fake f = { .gpio_a = 0xff };
    struct spi_expander e;
    const struct spi_expander_hal hal = { &f, transfer };

    CHECK_EQ_INT(0x40, spi_expander_start(&e, &hal));
    CHECK_EQ_INT(9, f.count);
    for (unsigned i = 0; i < 9 && i < f.count; ++i)
        CHECK(memcmp(f.frames[i], expected[i], 3) == 0);
    CHECK_EQ_INT(0x09, e.shadow_a);
    CHECK_EQ_INT(0xe0, e.shadow_b);
}

static void test_return_value_masks_bit6(void)
{
    struct fake f = { .gpio_a = 0xbf };
    struct spi_expander e;
    const struct spi_expander_hal hal = { &f, transfer };

    CHECK_EQ_INT(0, spi_expander_start(&e, &hal));
    CHECK_EQ_INT(0xbf, e.last_read_a);
}

int main(void)
{
    RUN(test_sequence_matches_reference);
    RUN(test_return_value_masks_bit6);
    return test_report("spi_expander");
}
