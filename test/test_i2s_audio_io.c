/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "../src/audio/i2s_audio_io.h"
#include "test.h"

#include <string.h>

/* ---- fakes ---- */

struct fake {
    uint32_t rx[16];
    unsigned rx_n, rx_i;
    bool pending;
    uint32_t tx[16];
    unsigned tx_n;
    int irq_end;
    enum i2s_hw_step steps[16];
    unsigned step_n;
    bool install_ok;
    int order[40];      /* 1 = rx read, 2 = tx write, 3 = tick, 4 = irq end */
    unsigned order_n;
};

static struct fake fk;
static struct i2s_audio_io io;
static struct audio_mixer mixer;
static struct audio_coding coding;
static struct rtp rtp;
static struct rtp_env env;
static int32_t tone_counter;

static void note(int what)
{
    if (fk.order_n < sizeof fk.order / sizeof fk.order[0])
        fk.order[fk.order_n++] = what;
}

static bool h_pending(void *c) { (void)c; return fk.pending; }
static uint32_t h_rx(void *c)
{
    (void)c;
    note(1);
    return fk.rx_i < fk.rx_n ? fk.rx[fk.rx_i++] : 0;
}
static void h_tx(void *c, uint32_t w)
{
    (void)c;
    note(2);
    if (fk.tx_n < 16)
        fk.tx[fk.tx_n++] = w;
}
static void h_end(void *c) { (void)c; ++fk.irq_end; note(4); }
static bool h_step(void *c, enum i2s_hw_step s)
{
    (void)c;
    if (fk.step_n < 16)
        fk.steps[fk.step_n++] = s;
    return s != I2S_STEP_INSTALL_ISR || fk.install_ok;
}

static void h_tones(void *c, struct audio_tone_mix *out)
{
    (void)c;
    note(3);
    ++tone_counter;
    out->local_active = true;
    out->local = tone_counter * 0x100000;   /* identifies the tick that produced the output */
}


static void setup(void)
{
    struct i2s_audio_hal hal = {NULL, h_pending, h_rx, h_tx, h_end, h_step};
    struct audio_mixer_hal mh = {NULL, NULL, NULL, h_tones, NULL};

    memset(&fk, 0, sizeof fk);
    fk.pending = true;
    fk.install_ok = true;
    tone_counter = 0;
    memset(&env, 0, sizeof env);
    memset(&coding, 0, sizeof coding);
    rtp_init(&rtp, &(struct rtp_hal){0}, &env);
    audio_mixer_init(&mixer, &mh, &rtp, &coding);
    i2s_audio_init(&io, &hal, &mixer);
}

/* ---- tests ---- */

static void isr_order_and_one_frame_lag(void)
{
    setup();
    fk.rx[0] = 0x11110000u;
    fk.rx[1] = 0x22220000u;
    fk.rx_n = 2;

    i2s_audio_isr(&io);
    /* rx, rx, tx, tx, tick, end: the outputs written now are the power-up zeros */
    const int want[] = {1, 1, 2, 2, 3, 4};
    CHECK_EQ_INT(6, fk.order_n);
    for (unsigned i = 0; i < 6 && i < fk.order_n; ++i)
        CHECK_EQ_INT(want[i], fk.order[i]);
    CHECK_EQ_INT(0, fk.tx[0]);
    CHECK_EQ_INT(0, fk.tx[1]);
    CHECK_EQ_INT(0x11110000, mixer.in_l);
    CHECK_EQ_INT(0x22220000, mixer.in_r);

    i2s_audio_isr(&io);
    CHECK_EQ_INT(0x100000, fk.tx[2]);   /* the tone value computed by the first tick */
    CHECK_EQ_INT(0x100000, fk.tx[3]);
    i2s_audio_isr(&io);
    CHECK_EQ_INT(0x200000, fk.tx[4]);
    CHECK_EQ_INT(3, tone_counter);
    CHECK_EQ_INT(3, fk.irq_end);
}

static void isr_without_pending_only_acknowledges(void)
{
    setup();
    fk.pending = false;
    i2s_audio_isr(&io);
    CHECK_EQ_INT(1, fk.order_n);
    CHECK_EQ_INT(4, fk.order[0]);
    CHECK_EQ_INT(0, fk.tx_n);
    CHECK_EQ_INT(0, tone_counter);
}

static void isr_negative_samples_pass_through(void)
{
    setup();
    fk.rx[0] = 0xfffe0000u;
    fk.rx[1] = 0x80000000u;
    fk.rx_n = 2;
    i2s_audio_isr(&io);
    CHECK_EQ_INT(-0x20000, mixer.in_l);
    CHECK_EQ_INT(INT32_MIN, mixer.in_r);
}

static void bring_up_sequence(void)
{
    static const enum i2s_hw_step want[] = {I2S_STEP_POWER_ON, I2S_STEP_IRQ_OFF, I2S_STEP_FORMAT,
                                            I2S_STEP_INSTALL_ISR, I2S_STEP_RELEASE, I2S_STEP_IRQ_ON,
                                            I2S_STEP_MCLK_ON};
    setup();
    CHECK(i2s_audio_start(&io));
    CHECK_EQ_INT(7, fk.step_n);
    for (unsigned i = 0; i < 7 && i < fk.step_n; ++i)
        CHECK_EQ_INT(want[i], fk.steps[i]);
}

static void bring_up_stops_when_no_vector(void)
{
    setup();
    fk.install_ok = false;
    CHECK(!i2s_audio_start(&io));
    CHECK_EQ_INT(4, fk.step_n);   /* the clock stays on and nothing is released */
    CHECK_EQ_INT(I2S_STEP_INSTALL_ISR, fk.steps[3]);
}

static void shutdown_sequence(void)
{
    static const enum i2s_hw_step want[] = {I2S_STEP_MCLK_OFF, I2S_STEP_IRQ_OFF, I2S_STEP_HOLD, I2S_STEP_POWER_OFF};
    setup();
    i2s_audio_stop(&io);
    CHECK_EQ_INT(4, fk.step_n);
    for (unsigned i = 0; i < 4 && i < fk.step_n; ++i)
        CHECK_EQ_INT(want[i], fk.steps[i]);
}

static void vic_mask(void)
{
    setup();
    i2s_audio_set_irq_enabled(&io, true);
    i2s_audio_set_irq_enabled(&io, false);
    CHECK_EQ_INT(I2S_STEP_VIC_ENABLE, fk.steps[0]);
    CHECK_EQ_INT(I2S_STEP_VIC_DISABLE, fk.steps[1]);
}

static void chip_select_decode(void)
{
    struct spi0_cs_line l;

    CHECK(spi0_cs_line(1, 4, &l));
    CHECK(l.gpio_port == 1 && l.byte_lane == 3 && l.mask == 0x04);
    CHECK(spi0_cs_line(1, 3, &l));
    CHECK(l.gpio_port == 0 && l.byte_lane == 0 && l.mask == 0x01);
    CHECK(spi0_cs_line(2, 9, &l));
    CHECK(l.gpio_port == 1 && l.byte_lane == 2 && l.mask == 0x10);
    CHECK(spi0_cs_line(2, 0, &l));
    CHECK(l.gpio_port == 0 && l.byte_lane == 0 && l.mask == 0x02);
    CHECK(spi0_cs_line(4, 0, &l));
    CHECK(l.gpio_port == 1 && l.byte_lane == 2 && l.mask == 0x20);
    CHECK(spi0_cs_line(4, 7, &l));
    CHECK(l.gpio_port == 1 && l.byte_lane == 2 && l.mask == 0x20);
    CHECK(!spi0_cs_line(0, 5, &l));
    CHECK(!spi0_cs_line(3, 5, &l));
    CHECK(!spi0_cs_line(8, 5, &l));
}

int main(void)
{
    RUN(isr_order_and_one_frame_lag);
    RUN(isr_without_pending_only_acknowledges);
    RUN(isr_negative_samples_pass_through);
    RUN(bring_up_sequence);
    RUN(bring_up_stops_when_no_vector);
    RUN(shutdown_sequence);
    RUN(vic_mask);
    RUN(chip_select_decode);
    return test_report("i2s_audio_io");
}
