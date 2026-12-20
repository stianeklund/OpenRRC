/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "port/lpc2387/port_radio_io.h"

#include <stddef.h>

#include "app/app_main.h"
#include "port/lpc2387/port_board.h"
#include "io/timers.h"
#include "port/lpc2387/lpc23xx_regs.h"
#include "port/lpc2387/port_gpio.h"
#include "port/lpc2387/port_vic.h"

/* ---- GPIO: pin names of the radioctrl_pin and radio_modes_pin enums. The level here
 * is the electrical pin level; any inversion before the pin is the callers' business. ---- */
struct pin {
    uint8_t port;
    uint8_t bit;
};

static const struct pin radio_pins[RC_PIN_COUNT] = {
    [RC_PIN_OUT0] = { 0, 21 },
    [RC_PIN_OUT1] = { 1, 24 },
    [RC_PIN_OUT2] = { 1, 23 },
    [RC_PIN_RTS0] = { 2, 8 },
    [RC_PIN_SENSE_P022] = { 0, 22 },
    [RC_PIN_SENSE_P119] = { 1, 19 },
    [RC_PIN_POWER_P130] = { 1, 30 },
    [RC_PIN_SENSE_P325] = { 3, 25 },
    [RC_PIN_RADIO_PTT] = { 3, 26 },
};

static const struct pin extra_pins[] = {
    [RADIO_MODES_PIN_P011] = { 0, 11 },
    [RADIO_MODES_PIN_P125] = { 1, 25 },
    [RADIO_MODES_PIN_P209] = { 2, 9 },
    [RADIO_MODES_PIN_P428] = { 4, 28 },
};

enum { FIO1DIR_RADIO_SIDE = 0x47f80000 };   /* port 1 direction word of a radio-side unit */

static void gpio_write_pin(void *ctx, enum radioctrl_pin pin, bool level)
{
    (void)ctx;
    if ((unsigned)pin < RC_PIN_COUNT) {
        gpio_write(radio_pins[pin].port, radio_pins[pin].bit, level);
    }
}

static bool gpio_read_pin(void *ctx, enum radioctrl_pin pin)
{
    (void)ctx;
    return (unsigned)pin < RC_PIN_COUNT && gpio_read(radio_pins[pin].port, radio_pins[pin].bit);
}

static bool gpio_read_extra(void *ctx, enum radio_modes_pin pin)
{
    (void)ctx;
    return (unsigned)pin < sizeof extra_pins / sizeof extra_pins[0] && gpio_read(extra_pins[pin].port, extra_pins[pin].bit);
}

static void gpio_write_extra(void *ctx, enum radio_modes_pin pin, bool level)
{
    (void)ctx;
    if ((unsigned)pin < sizeof extra_pins / sizeof extra_pins[0]) {
        gpio_write(extra_pins[pin].port, extra_pins[pin].bit, level);
    }
}

static bool gpio_read_port_pin(void *ctx, uint8_t port, uint8_t bit)
{
    (void)ctx;
    return port <= 4 && bit < 32 && gpio_read(port, bit);
}

static void gpio_configure_radio_outputs(void *ctx)
{
    (void)ctx;
    reg_write(gpio_reg(1, R_FIO0DIR), FIO1DIR_RADIO_SIDE);
}

void port_gpio_fill(struct platform_gpio_hal *hal)
{
    hal->write = gpio_write_pin;
    hal->read = gpio_read_pin;
    hal->read_extra = gpio_read_extra;
    hal->write_extra = gpio_write_extra;
    hal->read_port_pin = gpio_read_port_pin;
    hal->configure_radio_outputs = gpio_configure_radio_outputs;
}

/* ---- TIMER0 pulse link ---- */
enum {
    T0IR_ALL = 0xff, T0IR_CR1 = 0x20, T0EMR_EM1 = 0x2
};

static struct pulse g_pulse;

static void apply_rx(struct pulse_rx_regs regs)
{
    if (regs.set_mr0) {
        reg_write(R_T0MR0, regs.mr0);
    }
    if (regs.set_mcr) {
        reg_write(R_T0MCR, regs.mcr);
    }
}

static void timer0_capture_isr(void) PORT_IRQ_HANDLER;
static void timer0_capture_isr(void)
{
    if ((reg_read(R_T0IR) & T0IR_CR1) != 0) {
        apply_rx(pulse_rx_capture(&g_pulse, reg_read(R_T0CR1)));
    } else {
        apply_rx(pulse_rx_silence(&g_pulse));
    }
    reg_write(R_T0IR, T0IR_ALL);
    port_vic_end_of_interrupt();
}

static void timer0_replay_isr(void) PORT_IRQ_HANDLER;
static void timer0_replay_isr(void)
{
    const bool high = (reg_read(R_T0EMR) & T0EMR_EM1) != 0;
    const struct pulse_tx_step step = pulse_tx_match(&g_pulse, high, reg_read(R_T0MR1));
    if (step.stop) {
        reg_write(R_T0TCR, 0);
    } else {
        reg_write(R_T0MR1, step.mr1);
    }
    reg_write(R_T0IR, T0IR_ALL);
    port_vic_end_of_interrupt();
}

static void pulse_capture_init(void *ctx)
{
    (void)ctx;
    const struct app *app = port_app();
    const bool panel = app->radio.rc.cfg.control_panel;
    struct timer0_plan plan;
    if (!timer0_plan_for(panel, app->hw_rev, &plan)) {
        return;
    }
    /* A re-open keeps the pulse bytes, and a replay starts only while MCR == 8, which only the radio open writes. */
    if (!panel) {
        g_pulse.role = PULSE_ROLE_REPLAY;
    }
    reg_or(R_SCB_PCLKSEL0, plan.pclksel0_or);
    reg_or(R_SCB_PCONP, plan.pconp_or);
    reg_or(R_PINCON_PINSEL3, plan.pinsel3_or);
    if (panel) {
        reg_write(R_T0CCR, plan.ccr);
    } else {
        reg_write(R_T0MCR, plan.mcr);
        reg_write(R_T0EMR, plan.emr);
    }
    const bool installed = port_vic_install(plan.vic_irq, panel ? timer0_capture_isr : timer0_replay_isr, plan.vic_priority);
    if (installed && plan.start) {
        reg_write(R_T0TCR, 1);
    }
}

static void pulse_start(bool started, uint32_t mr1)
{
    if (started) {
        reg_write(R_T0MR1, mr1);
        reg_write(R_T0TCR, 1);
    }
}

static void pulse_play(void *ctx, const uint8_t *symbols, size_t count, uint8_t extra_replays)
{
    (void)ctx;
    uint32_t mr1 = 0;
    const bool started = pulse_tx_play(&g_pulse, symbols, count, extra_replays, reg_read(R_T0TC), &mr1);
    pulse_start(started, mr1);   /* mr1 is only valid after the call: never pass both in one argument list */
}

static void pulse_ptt_frame(void *ctx, bool on)
{
    (void)ctx;
    uint32_t mr1 = 0;
    const bool started = on ? pulse_tx_ptt_on(&g_pulse, reg_read(R_T0TC), &mr1) : pulse_tx_ptt_off(&g_pulse, reg_read(R_T0TC), &mr1);
    pulse_start(started, mr1);
}

/* The panel takes the 47-symbol frame its capture ISR completed. */
static bool pulse_mute_sequence_take(void *ctx, const uint8_t **data, size_t *len)
{
    (void)ctx;
    const uint8_t n = pulse_rx_take(&g_pulse, data);
    *len = n;
    return n != 0;
}

/* A frame captured before the call started is not delivered. */
static void pulse_mute_sequence_clear(void *ctx)
{
    (void)ctx;
    pulse_rx_clear(&g_pulse);
}

static void pulse_trace(void *ctx, bool on, void (*print)(void *ctx, const char *text), void *print_ctx)
{
    (void)ctx;
    g_pulse.debug = on;
    g_pulse.print = print;
    g_pulse.print_ctx = print_ctx;
}

void port_pulse_fill(struct platform_radio_hal *hal)
{
    hal->pulse_trace = pulse_trace;
    hal->mute_sequence_take = pulse_mute_sequence_take;
    hal->mute_sequence_clear = pulse_mute_sequence_clear;
    hal->pulse_play = pulse_play;
    hal->pulse_ptt_frame = pulse_ptt_frame;
    hal->pulse_capture_init = pulse_capture_init;
}
