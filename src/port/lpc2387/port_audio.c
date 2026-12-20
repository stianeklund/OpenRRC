/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "port/lpc2387/port_audio.h"

#include <stdbool.h>

#include "port/lpc2387/lpc23xx_regs.h"
#include "port/lpc2387/port_console.h"
#include "port/lpc2387/port_spi0.h"
#include "port/lpc2387/port_vic.h"

enum { CODEC_FRAME_LEN = 2, VIC_I2S_BIT = 1u << PORT_IRQ_I2S };

static struct audio_platform g_audio;
static const struct port_board *g_board;
static volatile unsigned g_i2s_mask_depth;
static volatile bool g_i2s_was_enabled;

/* The codec is write-only: the two bytes of a control word go out under select 1. */
static void codec_write(void *ctx, uint8_t byte0, uint8_t byte1)
{
    uint8_t frame[CODEC_FRAME_LEN] = { byte0, byte1 };

    (void)ctx;
    port_spi0_transfer(g_board, PORT_SPI0_SELECT_CODEC, frame, CODEC_FRAME_LEN);
}

/* The tone voices, the speech ring and the RTP jitter queue and tx buffers are also touched by the I2S interrupt. Sections nest;
 * only the outermost pair touches the VIC and restores the enable state the caller had. The outermost unmask reads the saved
 * state before it drops the depth (same order as port_usb_irq_unlock). */
static void audio_irq_mask(void *ctx, bool masked)
{
    (void)ctx;
    if (masked) {
        if (g_i2s_mask_depth++ != 0) {
            return;
        }
        g_i2s_was_enabled = (reg_read(R_VIC_IntEnable) & VIC_I2S_BIT) != 0;
        if (g_i2s_was_enabled) {
            port_vic_enable(PORT_IRQ_I2S, false);
        }
        return;
    }
    if (g_i2s_mask_depth == 0) {
        return;
    }
    const bool restore = g_i2s_was_enabled;
    if (--g_i2s_mask_depth != 0) {
        return;
    }
    if (restore) {
        port_vic_enable(PORT_IRQ_I2S, true);
    }
}

static const struct app *g_log_app;   /* audio_platform's bus context is NULL: the log needs the app */

static void log_text(void *ctx, uint8_t tag, const char *text)
{
    (void)ctx;
    app_log(g_log_app, tag, text);
}

void port_audio_fill(struct platform_audio_hal *hal, struct app *app, const struct port_board *board)
{
    const struct audio_platform_env env = {
        .settings = &app->settings,
        .hw_rev = &app->hw_rev,
        .mixer = &app->mixer,
        .flash = &app->flash,
        .bus_ctx = NULL,
        .codec_write = codec_write,
        .audio_irq_mask = audio_irq_mask,
        .log = log_text,
    };

    g_board = board;
    g_log_app = app;
    audio_platform_init(&g_audio, &env);
    audio_platform_fill(&g_audio, hal);
}

struct audio_platform *port_audio(void) { return &g_audio; }
