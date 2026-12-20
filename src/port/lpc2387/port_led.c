/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "port/lpc2387/port_led.h"

#include "port/lpc2387/port_gpio.h"

/* Pin and polarity per channel and board revision:
 *   status (0): revision > 1 P0.28 active low, else P4.28 active high
 *   call (1):   revision > 6 P0.22, else P1.19, active high
 *   audio (2):  P1.25 active high */
struct led_pin {
    uint8_t port;
    uint8_t bit;
    bool active_low;
};

static struct led_pin pin_of(enum status_led_channel channel, uint8_t hw_rev)
{
    switch (channel) {
    case STATUS_LED_STATUS:
        return hw_rev > 1 ? (struct led_pin){ 0, 28, true } : (struct led_pin){ 4, 28, false };
    case STATUS_LED_CALL:
        return hw_rev > 6 ? (struct led_pin){ 0, 22, false } : (struct led_pin){ 1, 19, false };
    case STATUS_LED_AUDIO:
    default:
        return (struct led_pin){ 1, 25, false };
    }
}

static void led_drive(void *ctx, enum status_led_channel channel, bool on)
{
    const struct port_board *board = ctx;
    if ((unsigned)channel >= STATUS_LED_CHANNEL_COUNT) {
        return;
    }
    const struct led_pin pin = pin_of(channel, board->hw_rev);
    gpio_write(pin.port, pin.bit, on != pin.active_low);
}

void port_led_fill(struct status_led_hal *hal, const struct port_board *board)
{
    hal->ctx = (void *)(uintptr_t)board;
    hal->drive = led_drive;
}
