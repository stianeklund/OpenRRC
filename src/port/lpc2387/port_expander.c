/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "port/lpc2387/port_expander.h"

#include "io/spi_expander.h"
#include "port/lpc2387/port_spi0.h"

static struct spi_expander g_expander;
static const struct port_board *g_board;

static void expander_transfer(void *ctx, uint8_t frame[SPI_EXPANDER_FRAME_LEN])
{
    (void)ctx;
    port_spi0_transfer(g_board, PORT_SPI0_SELECT_EXPANDER, frame, SPI_EXPANDER_FRAME_LEN);
}

/* The start-up's return value (GPIOA & 0x40) is not used. */
static void expander_init(void *ctx)
{
    const struct spi_expander_hal hal = { ctx, expander_transfer };

    (void)spi_expander_start(&g_expander, &hal);
}

void port_expander_fill(struct platform_system_hal *hal, const struct port_board *board)
{
    g_board = board;
    hal->io_expander_init = expander_init;
}
